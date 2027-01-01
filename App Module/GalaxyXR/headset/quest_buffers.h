/* SPDX-License-Identifier: AGPL-3.0-only */
/* Which buffers belong to which camera, and where to find them, was learned from LHSync by CreoleVR (MIT), see NOTICE.md */
#ifndef SS_QUEST_BUFFERS_H
#define SS_QUEST_BUFFERS_H
/*
 * The tracking cameras of a Quest write into dma buffers that only the sensors service holds. This borrows one thread of
 * that service for a moment, lets it send us copies of the file descriptors and puts it back exactly as it was. After
 * that we map the buffers read only in our own process, nothing of ours stays in the service.
 */
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define QB_SERVICE "vendor.oculus.hardware.sensors"
#define QB_MAX 64
#define QB_SCRATCH 1024

typedef struct { int fd, id; long size; } qb_buffer;

static long qb_text(const char *path, char *out, size_t cap)
{
	int f = open(path, O_RDONLY | O_CLOEXEC);
	if (f < 0) return -1;
	ssize_t n = read(f, out, cap - 1);
	close(f);
	out[n > 0 ? n : 0] = 0;
	return n;
}

static pid_t qb_service(void)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	pid_t found = 0;
	while (d && !found && (e = readdir(d))) {
		char path[300], text[256];
		if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
		snprintf(path, sizeof path, "/proc/%s/cmdline", e->d_name);
		if (qb_text(path, text, sizeof text) <= 0) continue;
		const char *base = strrchr(text, '/') ? strrchr(text, '/') + 1 : text;
		if (!strncmp(base, QB_SERVICE, strlen(QB_SERVICE)) && !strstr(base, "java")) found = atoi(e->d_name);
	}
	if (d) closedir(d);
	return found;
}

static int qb_order(const void *a, const void *b) { return ((const qb_buffer *)a)->id - ((const qb_buffer *)b)->id; }

/* the dma buffers of one size the service holds, in the order they were allocated. fd is the number in the service */
static int qb_list(pid_t pid, long size, qb_buffer *out, int cap)
{
	char path[300], text[512];
	snprintf(path, sizeof path, "/proc/%d/fd", (int)pid);
	DIR *d = opendir(path);
	struct dirent *e;
	int n = 0;
	while (d && (e = readdir(d))) {
		const char *at;
		if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
		snprintf(path, sizeof path, "/proc/%d/fd/%s", (int)pid, e->d_name);
		ssize_t r = readlink(path, text, sizeof text - 1);
		if (r <= 0) continue;
		text[r] = 0;
		if (!(at = strstr(text, "dmabuf:dmabuf"))) continue;
		qb_buffer b = { atoi(e->d_name), atoi(at + 13), 0 };
		snprintf(path, sizeof path, "/proc/%d/fdinfo/%s", (int)pid, e->d_name);
		if (qb_text(path, text, sizeof text) <= 0 || !(at = strstr(text, "size:"))) continue;
		b.size = atol(at + 5);
		int known = b.size != size;
		for (int i = 0; i < n; i++) known |= out[i].id == b.id;
		if (known) continue;
		if (n == cap) { n = -1; break; }
		out[n++] = b;
	}
	if (d) closedir(d);
	if (n > 0) qsort(out, n, sizeof *out, qb_order);
	return n;
}

#ifdef __aarch64__
typedef struct { uint64_t x[31], sp, pc, pstate; } qb_regs;

static int qb_registers(pid_t pid, qb_regs *r, int set)
{
	struct iovec v = { r, sizeof *r };
	return ptrace(set ? PTRACE_SETREGSET : PTRACE_GETREGSET, pid, (void *)NT_PRSTATUS, &v) ? -1 : 0;
}

/* waits for the next stop, at most two seconds */
static int qb_stop(pid_t pid)
{
	for (int i = 0; i < 20000; i++) {
		int s;
		pid_t r = waitpid(pid, &s, WNOHANG | __WALL);
		if (r == pid) return WIFSTOPPED(s) ? s >> 8 : -1;
		if (r < 0 && errno != EINTR) return -1;
		usleep(100);
	}
	return -1;
}

/* an svc instruction in libc that is not the one the thread is waiting in */
static uint64_t qb_svc(pid_t pid, int mem, uint64_t avoid)
{
	char path[64], line[512];
	uint64_t found = 0;
	snprintf(path, sizeof path, "/proc/%d/maps", (int)pid);
	FILE *f = fopen(path, "re");
	uint32_t *code = malloc(65536);
	while (f && code && !found && fgets(line, sizeof line, f)) {
		unsigned long a, b;
		char mode[8];
		if (!strstr(line, "/libc.so") || sscanf(line, "%lx-%lx %7s", &a, &b, mode) != 3 || mode[2] != 'x') continue;
		for (uint64_t at = a; at < b && !found; at += 65536) {
			ssize_t n = pread64(mem, code, 65536, (off64_t)at);
			for (ssize_t i = 0; i < n / 4 && !found; i++) if (code[i] == 0xd4000001u && at + 4 * i != avoid && at + 4 * i + 4 != avoid) found = at + 4 * i;
		}
	}
	free(code);
	if (f) fclose(f);
	return found;
}

static int qb_call(pid_t pid, const qb_regs *base, uint64_t svc, long number, uint64_t a, uint64_t b, uint64_t c, long *result)
{
	qb_regs r = *base;
	r.x[0] = a; r.x[1] = b; r.x[2] = c;
	r.x[3] = r.x[4] = r.x[5] = 0;
	r.x[8] = (uint64_t)number;
	r.pc = svc;
	if (qb_registers(pid, &r, 1)) return -1;
	for (int i = 0; i < 2; i++) if (ptrace(PTRACE_SYSCALL, pid, 0, 0) || qb_stop(pid) != (SIGTRAP | 0x80)) return -1;
	if (qb_registers(pid, &r, 0) || r.pc != svc + 4) return -1;
	*result = (long)r.x[0];
	return 0;
}
#endif

/* replaces the numbers in list by our own descriptors. 0 when all of them arrived, else why is set */
static int qb_take(pid_t pid, qb_buffer *list, int count, char *why, size_t whySize)
{
#ifdef __aarch64__
	struct packet {
		struct sockaddr_un to;
		struct msghdr head;
		struct iovec part;
		char byte[8];
		union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int) * QB_MAX)]; } control;
	} p;
	_Static_assert(sizeof(struct packet) <= QB_SCRATCH, "the packet has to fit into the scratch space");
	uint8_t kept[QB_SCRATCH], random[8];
	char path[64];
	qb_regs old;
	uint64_t mask = 0, all = ~0ull;
	int in = -1, mem = -1, seized = 0, saved = 0, masked = 0, broken = 0, ok = 0;
	long made = -1, sent = -1, closed = -1;
	const char *step = "socket";
#define QB_FAIL(text) do { step = text; goto done; } while (0)

	if (count < 1 || count > QB_MAX || getrandom(random, sizeof random, 0) != sizeof random) QB_FAIL("arguments");
	memset(&p, 0, sizeof p);
	p.to.sun_family = AF_UNIX;
	int name = 1;
	for (int i = 0; i < 8; i++) name += snprintf(p.to.sun_path + name, 3, "%02x", random[i]);
	socklen_t length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + name);
	if ((in = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0 || bind(in, (struct sockaddr *)&p.to, length)) goto done;
	snprintf(path, sizeof path, "/proc/%d/mem", (int)pid);
	if ((mem = open(path, O_RDWR | O_CLOEXEC)) < 0) QB_FAIL("memory");

	if (ptrace(PTRACE_SEIZE, pid, 0, PTRACE_O_TRACESYSGOOD)) QB_FAIL("attach");
	seized = 1;
	if (ptrace(PTRACE_INTERRUPT, pid, 0, 0) || qb_stop(pid) < 0) QB_FAIL("stop");
	if (qb_registers(pid, &old, 0)) QB_FAIL("registers");
	uint64_t svc = qb_svc(pid, mem, old.pc), at = (old.sp - QB_SCRATCH - 256) & ~15ull;
	if (!svc) QB_FAIL("system call");
	if (pread64(mem, kept, sizeof kept, (off64_t)at) != sizeof kept) QB_FAIL("stack");
	if (ptrace(PTRACE_GETSIGMASK, pid, 8, &mask) || ptrace(PTRACE_SETSIGMASK, pid, 8, &all)) QB_FAIL("signals");
	masked = 1;

	p.byte[0] = 1;
	p.part.iov_base = (void *)(at + offsetof(struct packet, byte));
	p.part.iov_len = 1;
	p.control.align.cmsg_level = SOL_SOCKET;
	p.control.align.cmsg_type = SCM_RIGHTS;
	p.control.align.cmsg_len = CMSG_LEN(sizeof(int) * count);
	for (int i = 0; i < count; i++) memcpy(CMSG_DATA(&p.control.align) + sizeof(int) * i, &list[i].fd, sizeof(int));
	p.head.msg_name = (void *)at;
	p.head.msg_namelen = length;
	p.head.msg_iov = (void *)(at + offsetof(struct packet, part));
	p.head.msg_iovlen = 1;
	p.head.msg_control = (void *)(at + offsetof(struct packet, control));
	p.head.msg_controllen = CMSG_SPACE(sizeof(int) * count);
	saved = 1;
	if (pwrite64(mem, &p, sizeof p, (off64_t)at) != sizeof p) QB_FAIL("write");

	step = "send";
	broken = qb_call(pid, &old, svc, __NR_socket, AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, &made);
	if (!broken && made >= 0) {
		broken = qb_call(pid, &old, svc, __NR_sendmsg, (uint64_t)made, at + offsetof(struct packet, head), MSG_DONTWAIT | MSG_NOSIGNAL, &sent);
		if (!broken) broken = qb_call(pid, &old, svc, __NR_close, (uint64_t)made, 0, 0, &closed);
	}
	ok = !broken && sent == 1;
done:
	if (saved) (void)!pwrite64(mem, kept, sizeof kept, (off64_t)at);
	if (masked) { qb_registers(pid, &old, 1); ptrace(PTRACE_SETSIGMASK, pid, 8, &mask); }
	if (seized) ptrace(PTRACE_DETACH, pid, 0, 0);
	if (mem >= 0) close(mem);
	if (!ok) snprintf(why, whySize, "%s failed (%s, %ld %ld)", step, strerror(errno), made, sent);
	if (ok) {
		char byte[8];
		union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int) * QB_MAX)]; } control;
		struct iovec part = { byte, sizeof byte };
		struct msghdr head = { .msg_iov = &part, .msg_iovlen = 1, .msg_control = &control, .msg_controllen = sizeof control };
		int got[QB_MAX], n = 0;
		if (recvmsg(in, &head, MSG_DONTWAIT | MSG_CMSG_CLOEXEC) == 1)
			for (struct cmsghdr *c = CMSG_FIRSTHDR(&head); c; c = CMSG_NXTHDR(&head, c))
				if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) { n = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int)); memcpy(got, CMSG_DATA(c), n * sizeof(int)); }
		ok = n == count && !(head.msg_flags & MSG_CTRUNC);
		for (int i = 0; i < n; i++) if (ok) list[i].fd = got[i]; else close(got[i]);
		if (!ok) snprintf(why, whySize, "%d of %d buffers arrived", n, count);
	}
	if (in >= 0) close(in);
#undef QB_FAIL
	return ok ? 0 : -1;
#else
	(void)pid; (void)list; (void)count;
	snprintf(why, whySize, "not on this processor");
	return -1;
#endif
}
#endif
