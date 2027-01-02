// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "IPCClient.h"

#include <string>
#include <stdexcept>

#ifndef _WIN32
#include "Folders.h"
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

static void CloseHandle(HANDLE h) { close(h); }
static void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#else
static std::string LastErrorString(DWORD lastError)
{
	LPSTR buffer = nullptr;
	size_t size = FormatMessageA(
		FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
		NULL, lastError, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&buffer, 0, NULL
	);

	std::string message(buffer, size);
	LocalFree(buffer);
	return message;
}
#endif

IPCClient::~IPCClient()
{
	if (pipe && pipe != INVALID_HANDLE_VALUE)
		CloseHandle(pipe);
}

void IPCClient::Connect()
{
	const int maxAttempts = 3;
	DWORD delayMs = 2000;

	for (int attempt = 1; attempt <= maxAttempts; ++attempt)
	{
		try
		{
			ConnectInternal();
			return;
		}
		catch (const std::runtime_error& e)
		{
			if (pipe && pipe != INVALID_HANDLE_VALUE)
				CloseHandle(pipe);
			pipe = INVALID_HANDLE_VALUE;

			if (attempt >= 3)
				throw;

			fprintf(stderr, "IPC connect failed (attempt %d/3), retrying in %lums: %s\n", attempt, static_cast<unsigned long>(delayMs), e.what());
			Sleep(delayMs);
			delayMs *= 2;
		}
	}
}

bool IPCClient::TryConnect()
{
	try
	{
		ConnectInternal(100);
		return true;
	}
	catch (const std::runtime_error&)
	{
		Disconnect();
		return false;
	}
}

void IPCClient::Disconnect()
{
	if (pipe && pipe != INVALID_HANDLE_VALUE)
		CloseHandle(pipe);
	pipe = INVALID_HANDLE_VALUE;
}

protocol::Response IPCClient::SendBlocking(const protocol::Request &request)
{
	if (!IsConnected())
		return protocol::Response(protocol::ResponseInvalid);
	try
	{
		Send(request);
		return Receive();
	}
	catch (const std::runtime_error&)
	{
		Disconnect();
		return protocol::Response(protocol::ResponseInvalid);
	}
}

void IPCClient::Send(const protocol::Request &request)
{
#ifdef _WIN32
	DWORD bytesWritten;
	BOOL success = WriteFile(pipe, &request, sizeof request, &bytesWritten, 0);
	if (!success)
	{
		throw std::runtime_error("Error writing IPC request. Error: " + LastErrorString(GetLastError()));
	}
#else
	if (send(pipe, &request, sizeof request, MSG_NOSIGNAL) != sizeof request)
		throw std::runtime_error(std::string("Error writing IPC request. Error: ") + strerror(errno));
#endif
}

protocol::Response IPCClient::Receive()
{
	protocol::Response response(protocol::ResponseInvalid);
#ifdef _WIN32
	DWORD bytesRead;

	BOOL success = ReadFile(pipe, &response, sizeof response, &bytesRead, 0);
	if (!success)
	{
		DWORD lastError = GetLastError();
		if (lastError != ERROR_MORE_DATA)
		{
			throw std::runtime_error("Error reading IPC response. Error: " + LastErrorString(lastError));
		}
	}
#else
	const ssize_t bytesRead = recv(pipe, &response, sizeof response, MSG_TRUNC);
	if (bytesRead <= 0)
		throw std::runtime_error(std::string("Error reading IPC response. Error: ") + (bytesRead ? strerror(errno) : "closed"));
#endif

	if (bytesRead != sizeof response)
	{
		otherVersion = true;
		throw std::runtime_error("Invalid IPC response with size " + std::to_string(bytesRead));
	}

	return response;
}

void IPCClient::ConnectInternal(DWORD waitMs)
{
#ifdef _WIN32
	LPCTSTR pipeName = TEXT(SPACESYNC_PIPE_NAME);
	WaitNamedPipe(pipeName, waitMs);
	pipe = CreateFile(pipeName, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
	if (pipe == INVALID_HANDLE_VALUE)
	{
		throw std::runtime_error("SpaceSync driver unavailable. Make sure SteamVR is running and the SpaceSync add-on is enabled in SteamVR settings.");
	}

	DWORD mode = PIPE_READMODE_MESSAGE;
	if (!SetNamedPipeHandleState(pipe, &mode, 0, 0))
	{
		throw std::runtime_error("Couldn't set pipe mode. Error: " + LastErrorString(GetLastError()));
	}
#else
	(void)waitMs;
	sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	const std::string name = folders::SocketName(SPACESYNC_SOCKET_NAME);
	memcpy(address.sun_path, name.data(), name.size());
	Disconnect();
	pipe = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	const timeval patience = { 5, 0 };
	if (pipe != INVALID_HANDLE_VALUE)
		setsockopt(pipe, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
	if (pipe == INVALID_HANDLE_VALUE || connect(pipe, reinterpret_cast<sockaddr*>(&address), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size())))
		throw std::runtime_error("SpaceSync driver unavailable. Make sure SteamVR is running and the SpaceSync add-on is enabled in SteamVR settings.");
#endif

	Send(protocol::Request(protocol::RequestHandshake));
	auto response = Receive();

	otherVersion = response.type != protocol::ResponseHandshake || response.protocol.version != protocol::Version;
	if (otherVersion)
	{
		throw std::runtime_error(
			"Incorrect driver version installed, try reinstalling SpaceSync. (Client: " +
			std::to_string(protocol::Version) + ", Driver: " +
			std::to_string(response.protocol.version) + ")"
		);
	}
}
