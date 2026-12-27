#pragma once

#include <memory>
#include <string>

#include "Address.h"
#include "ConnIO.h"

struct SshConnectOptions {
	CAddress address;
	std::string username;
	std::string term_type;
	int cols = 80;
	int rows = 24;
	std::string known_hosts_path;
	HWND parent_hwnd = nullptr;
};

std::shared_ptr<CConnIO> CreateSshConn(
	const SshConnectOptions& options,
	std::shared_ptr<CConnEventDelegate> delegate);
