// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "IPCServer.h"
#include "Logging.h"
#include "ServerTrackedDeviceProvider.h"

#ifndef _WIN32
#include "Folders.h"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <vector>
#endif

void IPCServer::HandleRequest(const protocol::Request &request, protocol::Response &response)
{
	switch (request.type)
	{
	case protocol::RequestHandshake:
		response.type = protocol::ResponseHandshake;
		response.protocol.version = protocol::Version;
		break;

	case protocol::RequestSetDeviceTransform:
		driver->SetDeviceTransform(request.setDeviceTransform);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestSetHmdTracker:
		driver->SetHmdTracker(request.setHmdTracker);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestSetSlamSync:
		driver->SetSlamSync(request.setSlamSync);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestSetOneEuro:
		driver->SetOneEuro(request.setOneEuro);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestGetStatus:
		driver->GetStatus(response.status);
		response.type = protocol::ResponseStatus;
		break;

	case protocol::RequestSetUniverseLock:
		driver->SetUniverseLock(request.setUniverseLock);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestGetReferencePositions:
		driver->GetReferencePositions(response.referencePositions);
		response.type = protocol::ResponseReferencePositions;
		break;

	case protocol::RequestSetLightSync:
		driver->SetLightSync(request.setLightSync);
		response.type = protocol::ResponseSuccess;
		break;

	case protocol::RequestGetLightSyncStatus:
		driver->GetLightSyncStatus(response.lightSyncStatus);
		response.type = protocol::ResponseLightSyncStatus;
		break;

	case protocol::RequestGetMotion:
		driver->GetMotion(request.getMotion.openVRID, response.motion);
		response.type = protocol::ResponseMotion;
		break;

	default:
		LOG("Invalid IPC request: %d", request.type);
		break;
	}
}

IPCServer::~IPCServer()
{
	Stop();
}

#ifdef _WIN32
void IPCServer::Run()
{
	mainThread = std::thread(RunThread, this);
}

void IPCServer::Stop()
{
	TRACE("IPCServer::Stop()");
	if (!running)
		return;

	stop = true;
	SetEvent(connectEvent);
	mainThread.join();
	running = false;
	TRACE("IPCServer::Stop() finished");
}

IPCServer::PipeInstance *IPCServer::CreatePipeInstance(HANDLE pipe)
{
	auto pipeInst = new PipeInstance;
	pipeInst->pipe = pipe;
	pipeInst->server = this;
	pipes.insert(pipeInst);
	return pipeInst;
}

void IPCServer::ClosePipeInstance(PipeInstance *pipeInst)
{
	DisconnectNamedPipe(pipeInst->pipe);
	CloseHandle(pipeInst->pipe);
	pipes.erase(pipeInst);
	delete pipeInst;
}

void IPCServer::RunThread(IPCServer *_this)
{
	_this->running = true;
	LPCTSTR pipeName = TEXT(SPACESYNC_PIPE_NAME);

	HANDLE connectEvent = _this->connectEvent = CreateEvent(0, TRUE, TRUE, 0);
	if (!connectEvent)
	{
		LOG("CreateEvent failed in RunThread. Error: %d", GetLastError());
		return;
	}

	OVERLAPPED connectOverlap;
	connectOverlap.hEvent = connectEvent;

	HANDLE nextPipe;
	BOOL connectPending = CreateAndConnectInstance(&connectOverlap, nextPipe);

	while (!_this->stop)
	{
		DWORD wait = WaitForSingleObjectEx(connectEvent, INFINITE, TRUE);

		if (_this->stop)
		{
			break;
		}
		else if (wait == 0)
		{
			// When connectPending is false, the last call to CreateAndConnectInstance
			// picked up a connected client and triggered this event, so we can simply
			// create a new pipe instance for it. If true, the client was still pending
			// connection when CreateAndConnectInstance returned, so this event was triggered
			// internally and we need to flush out the result, or something like that.
			if (connectPending)
			{
				DWORD bytesConnect;
				BOOL success = GetOverlappedResult(nextPipe, &connectOverlap, &bytesConnect, FALSE);
				if (!success)
				{
					LOG("GetOverlappedResult failed in RunThread. Error: %d", GetLastError());
					return;
				}
			}

			LOG("IPC client connected");

			auto pipeInst = _this->CreatePipeInstance(nextPipe);
			CompletedWriteCallback(0, sizeof protocol::Response, (LPOVERLAPPED) pipeInst);

			connectPending = CreateAndConnectInstance(&connectOverlap, nextPipe);
		}
		else if (wait != WAIT_IO_COMPLETION)
		{
			printf("WaitForSingleObjectEx failed in RunThread. Error %d", GetLastError());
			return;
		}
	}

	// wait a bit, the callbacks still have to close the pipes
	for (auto &pipeInst : _this->pipes)
		CancelIoEx(pipeInst->pipe, nullptr);
	for (int i = 0; i < 50 && !_this->pipes.empty(); i++)
		SleepEx(10, TRUE);
}

BOOL IPCServer::CreateAndConnectInstance(LPOVERLAPPED overlap, HANDLE &pipe)
{
	pipe = CreateNamedPipe(
		TEXT(SPACESYNC_PIPE_NAME),
		PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
		PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
		PIPE_UNLIMITED_INSTANCES,
		sizeof protocol::Request,
		sizeof protocol::Response,
		1000,
		0
	);

	if (pipe == INVALID_HANDLE_VALUE)
	{
		LOG("CreateNamedPipe failed. Error: %d", GetLastError());
		return FALSE;
	}

	ConnectNamedPipe(pipe, overlap);

	switch(GetLastError())
	{
	case ERROR_IO_PENDING:
		// Mark a pending connection by returning true, and when the connection
		// completes an event will trigger automatically.
		return TRUE;

	case ERROR_PIPE_CONNECTED:
		// Signal the event loop that a client is connected.
		if (SetEvent(overlap->hEvent))
			return FALSE;
	}

	LOG("ConnectNamedPipe failed. Error: %d", GetLastError());
	return FALSE;
}

void IPCServer::CompletedReadCallback(DWORD err, DWORD bytesRead, LPOVERLAPPED overlap)
{
	PipeInstance *pipeInst = (PipeInstance *) overlap;
	BOOL success = FALSE;

	if (err == 0 && bytesRead > 0)
	{
		if (bytesRead == sizeof protocol::Request || pipeInst->request.type == protocol::RequestHandshake)
			pipeInst->server->HandleRequest(pipeInst->request, pipeInst->response);
		else
			pipeInst->response.type = protocol::ResponseInvalid;
		success = WriteFileEx(
			pipeInst->pipe,
			&pipeInst->response,
			sizeof protocol::Response,
			overlap,
			(LPOVERLAPPED_COMPLETION_ROUTINE) CompletedWriteCallback
		);
	}

	if (!success)
	{
		if (err == ERROR_BROKEN_PIPE)
		{
			LOG("IPC client disconnecting normally");
		}
		else
		{
			LOG("IPC client disconnecting due to error (via CompletedReadCallback), error: %d, bytesRead: %d", err, bytesRead);
		}
		pipeInst->server->ClosePipeInstance(pipeInst);
	}
}

void IPCServer::CompletedWriteCallback(DWORD err, DWORD bytesWritten, LPOVERLAPPED overlap)
{
	PipeInstance *pipeInst = (PipeInstance *) overlap;
	BOOL success = FALSE;

	if (err == 0 && bytesWritten == sizeof protocol::Response)
	{
		success = ReadFileEx(
			pipeInst->pipe,
			&pipeInst->request,
			sizeof protocol::Request,
			overlap,
			(LPOVERLAPPED_COMPLETION_ROUTINE) CompletedReadCallback
		);
	}

	if (!success)
	{
		LOG("IPC client disconnecting due to error (via CompletedWriteCallback), error: %d, bytesWritten: %d", err, bytesWritten);
		pipeInst->server->ClosePipeInstance(pipeInst);
	}
}

#else

void IPCServer::Run()
{
	sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	const std::string name = folders::SocketName(SPACESYNC_SOCKET_NAME);
	memcpy(address.sun_path, name.data(), name.size());
	const socklen_t size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size());

	stop = false;
	wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (wake < 0 || listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&address), size) || listen(listener, 8))
	{
		LOG("IPC socket could not be opened: %s", strerror(errno));
		if (listener >= 0)
			close(listener);
		if (wake >= 0)
			close(wake);
		listener = wake = -1;
		return;
	}
	mainThread = std::thread([this] { Serve(); });
}

void IPCServer::Stop()
{
	if (!mainThread.joinable())
		return;
	stop = true;
	eventfd_write(wake, 1);
	mainThread.join();
	close(listener);
	close(wake);
	listener = wake = -1;
}

void IPCServer::Serve()
{
	std::vector<pollfd> all = { { wake, POLLIN, 0 }, { listener, POLLIN, 0 } };
	while (!stop)
	{
		if (poll(all.data(), all.size(), -1) < 0 && errno != EINTR)
			break;
		if (stop)
			break;
		for (size_t i = all.size(); i-- > 2;)
		{
			if (!all[i].revents)
				continue;
			protocol::Request request;
			protocol::Response response;
			ssize_t got = recv(all[i].fd, &request, sizeof request, 0);
			if (got < 0 && (errno == EAGAIN || errno == EINTR))
				continue;
			bool open = got > 0;
			if (open)
			{
				if (got == sizeof request || (got >= static_cast<ssize_t>(sizeof request.type) && request.type == protocol::RequestHandshake))
					HandleRequest(request, response);
				open = send(all[i].fd, &response, sizeof response, MSG_NOSIGNAL) == sizeof response;
			}
			if (!open)
			{
				LOG("IPC client disconnected");
				close(all[i].fd);
				all.erase(all.begin() + i);
			}
		}
		if (all[1].revents)
		{
			int client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
			ucred who = {};
			socklen_t size = sizeof who;
			if (client >= 0 && (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &who, &size) || who.uid != getuid() || all.size() > 16))
				close(client);
			else if (client >= 0)
			{
				LOG("IPC client connected");
				all.push_back({ client, POLLIN, 0 });
			}
		}
	}
	for (size_t i = 2; i < all.size(); i++)
		close(all[i].fd);
}

#endif
