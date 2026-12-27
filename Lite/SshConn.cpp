#include <winsock2.h>
#include <ws2tcpip.h>
#include <libssh2.h>

#include "SshConn.h"
#include "SshHelpers.h"

#include <atomic>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kHandshakeTimeoutMs = 15000;
constexpr DWORD kWaitTimeoutMs = 250;
constexpr size_t kReceiveBufferSize = 4096;

struct Libssh2Runtime {
	Libssh2Runtime()
	{
		initialized = (libssh2_init(0) == 0);
	}

	~Libssh2Runtime()
	{
		if (initialized)
			libssh2_exit();
	}

	bool initialized = false;
};

bool EnsureLibssh2Initialized()
{
	static Libssh2Runtime runtime;
	return runtime.initialized;
}

std::mutex& KnownHostsMutex()
{
	static std::mutex mu;
	return mu;
}

std::string HostKeyTypeName(int type)
{
	switch (type) {
	case LIBSSH2_HOSTKEY_TYPE_RSA:
		return "ssh-rsa";
	case LIBSSH2_HOSTKEY_TYPE_DSS:
		return "ssh-dss";
	case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
		return "ecdsa-sha2-nistp256";
	case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
		return "ecdsa-sha2-nistp384";
	case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
		return "ecdsa-sha2-nistp521";
	case LIBSSH2_HOSTKEY_TYPE_ED25519:
		return "ssh-ed25519";
	default:
		return "unknown";
	}
}

void LogSshError(const char* operation, LIBSSH2_SESSION* session, int rc)
{
	char* errmsg = nullptr;
	int errmsg_len = 0;
	if (session)
		libssh2_session_last_error(session, &errmsg, &errmsg_len, 0);

	char message[256];
	sprintf_s(
		message,
		"SSH %s failed (rc=%d): %s\r\n",
		operation,
		rc,
		(errmsg && errmsg_len > 0) ? errmsg : "");
	OutputDebugStringA(message);
}

std::string ReadTextFile(const std::string& path)
{
	std::ifstream ifs(path, std::ios::in | std::ios::binary);
	if (!ifs)
		return std::string();
	std::ostringstream oss;
	oss << ifs.rdbuf();
	return oss.str();
}

void WriteTextFile(const std::string& path, const std::string& content)
{
	std::ofstream ofs(path, std::ios::out | std::ios::binary | std::ios::trunc);
	if (!ofs)
		return;
	ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

enum class SshState {
	NEW = 0,
	CONNECTING = 1,
	ESTABLISHED = 2,
	CLOSED = 3,
};

class CSshConnIO : public CConnIO {
public:
	CSshConnIO(
		SshConnectOptions options,
		std::shared_ptr<CConnEventDelegate> delegate)
		: options_(std::move(options))
		, delegate_(std::move(delegate))
		, wakeup_event_(WSACreateEvent())
	{
	}

	~CSshConnIO() override
	{
		Close();
		if (worker_thread_.joinable())
			worker_thread_.join();
		if (wakeup_event_ != WSA_INVALID_EVENT) {
			WSACloseEvent(wakeup_event_);
			wakeup_event_ = WSA_INVALID_EVENT;
		}
	}

	bool Connect() override
	{
		SshState expected = SshState::NEW;
		if (!state_.compare_exchange_strong(expected, SshState::CONNECTING))
			return false;

		if (!EnsureLibssh2Initialized() || wakeup_event_ == WSA_INVALID_EVENT) {
			state_ = SshState::CLOSED;
			NotifyConnect(false);
			return false;
		}

		try {
			worker_thread_ = std::thread(&CSshConnIO::Run, this);
		}
		catch (...) {
			state_ = SshState::CLOSED;
			NotifyConnect(false);
			return false;
		}
		return true;
	}

	int Send(const void* data, size_t length) override
	{
		if (state_ != SshState::ESTABLISHED)
			return static_cast<int>(length);
		if (!data || length == 0)
			return 0;

		{
			std::lock_guard<std::mutex> lock(queue_mu_);
			const auto* bytes = static_cast<const char*>(data);
			send_queue_.insert(send_queue_.end(), bytes, bytes + length);
		}
		SignalWakeup();
		return static_cast<int>(length);
	}

	void Shutdown() override
	{
		Close();
	}

	void Close() override
	{
		{
			std::lock_guard<std::mutex> lock(callback_mu_);
			SshState old = state_.exchange(SshState::CLOSED);
			if (old == SshState::CLOSED)
				return;
			stop_requested_ = true;
		}
		SignalWakeup();
		CloseSocketIfConnecting();
		if (connected_)
			NotifyClose();
	}

	bool IsSecure() const override { return true; }
	bool IsTelnet() const override { return false; }

	void Resize(int cols, int rows) override
	{
		if (cols <= 0 || rows <= 0)
			return;
		{
			std::lock_guard<std::mutex> lock(queue_mu_);
			pending_cols_ = cols;
			pending_rows_ = rows;
			has_pending_resize_ = true;
		}
		SignalWakeup();
	}

	bool SendKeepAlive() override
	{
		if (state_ != SshState::ESTABLISHED)
			return true;
		{
			std::lock_guard<std::mutex> lock(queue_mu_);
			pending_keepalive_ = true;
		}
		SignalWakeup();
		return true;
	}

	std::string Description() const override { return "libssh2 SSH"; }

private:
	void SignalWakeup()
	{
		if (wakeup_event_ != WSA_INVALID_EVENT)
			WSASetEvent(wakeup_event_);
	}

	void CloseSocketIfConnecting()
	{
		SOCKET s = INVALID_SOCKET;
		{
			std::lock_guard<std::mutex> lock(sock_mu_);
			if (!in_io_loop_ && sock_ != INVALID_SOCKET) {
				s = sock_;
				sock_ = INVALID_SOCKET;
			}
		}
		if (s != INVALID_SOCKET) {
			shutdown(s, SD_BOTH);
			closesocket(s);
		}
	}

	void NotifyConnect(bool success)
	{
		std::lock_guard<std::mutex> lock(callback_mu_);
		if (connect_notified_)
			return;
		connect_notified_ = true;
		if (delegate_)
			delegate_->OnConnect(success);
	}

	void NotifyClose()
	{
		std::lock_guard<std::mutex> lock(callback_mu_);
		if (close_notified_)
			return;
		close_notified_ = true;
		if (delegate_)
			delegate_->OnClose();
	}

	SOCKET ConnectTcp(const std::string& host, unsigned short port)
	{
		addrinfo hints = {};
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;

		const std::string portStr = std::to_string(port);
		addrinfo* result = nullptr;
		if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &result) != 0)
			return INVALID_SOCKET;

		SOCKET connectedSock = INVALID_SOCKET;
		for (addrinfo* rp = result; rp != nullptr && !stop_requested_; rp = rp->ai_next) {
			SOCKET s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
			if (s == INVALID_SOCKET)
				continue;

			{
				std::lock_guard<std::mutex> lock(sock_mu_);
				if (stop_requested_) {
					closesocket(s);
					break;
				}
				sock_ = s;
			}

			int nodelay = 1;
			setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

			if (connect(s, rp->ai_addr, static_cast<int>(rp->ai_addrlen)) == 0) {
				connectedSock = s;
				break;
			}

			{
				std::lock_guard<std::mutex> lock(sock_mu_);
				if (sock_ == s)
					sock_ = INVALID_SOCKET;
			}
			closesocket(s);
		}

		freeaddrinfo(result);
		return connectedSock;
	}

	bool VerifyHostKey(LIBSSH2_SESSION* session, const std::string& host, unsigned short port)
	{
		size_t keyLen = 0;
		int keyType = LIBSSH2_HOSTKEY_TYPE_UNKNOWN;
		const char* hostKey = libssh2_session_hostkey(session, &keyLen, &keyType);
		if (!hostKey || keyLen == 0)
			return false;

		const char* sha256Raw = libssh2_hostkey_hash(session, LIBSSH2_HOSTKEY_HASH_SHA256);
		if (!sha256Raw)
			return false;

		const std::string keyTypeName = HostKeyTypeName(keyType);
		const std::string fingerprint = SshHelpers::FormatSha256Fingerprint(
			reinterpret_cast<const unsigned char*>(sha256Raw), 32);
		if (fingerprint.empty())
			return false;

		if (options_.known_hosts_path.empty())
			return true;

		SshHelpers::HostKeyCheckResult result = SshHelpers::HostKeyCheckResult::NotFound;
		std::string expectedFingerprint;
		{
			std::lock_guard<std::mutex> lock(KnownHostsMutex());
			SshHelpers::KnownHostsStore store;
			store.Parse(ReadTextFile(options_.known_hosts_path));
			result = store.Check(host, port, keyTypeName, fingerprint, &expectedFingerprint);
			if (result == SshHelpers::HostKeyCheckResult::NotFound) {
				store.Upsert(host, port, keyTypeName, fingerprint);
				WriteTextFile(options_.known_hosts_path, store.Serialize());
				return true;
			}
		}

		if (result == SshHelpers::HostKeyCheckResult::Match)
			return true;

		if (stop_requested_)
			return false;

		auto asciiToWide = [](const std::string& s) {
			return std::wstring(s.begin(), s.end());
		};
		std::wostringstream oss;
		oss << L"站台 " << asciiToWide(host) << L":" << port << L" 的 SSH 主機金鑰已變更！\n\n"
			<< L"金鑰類型：" << asciiToWide(keyTypeName) << L"\n"
			<< L"先前指紋：" << asciiToWide(expectedFingerprint) << L"\n"
			<< L"目前指紋：" << asciiToWide(fingerprint) << L"\n\n"
			<< L"請確認是否為站台更換金鑰。\n"
			<< L"是否信任新金鑰並繼續連線？";
		const std::wstring prompt = oss.str();

		const int answer = MessageBoxW(
			options_.parent_hwnd,
			prompt.c_str(),
			L"PCMan SSH 安全警告",
			MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
		if (answer != IDYES)
			return false;

		{
			std::lock_guard<std::mutex> lock(KnownHostsMutex());
			SshHelpers::KnownHostsStore store;
			store.Parse(ReadTextFile(options_.known_hosts_path));
			store.Upsert(host, port, keyTypeName, fingerprint);
			WriteTextFile(options_.known_hosts_path, store.Serialize());
		}
		return true;
	}

	bool Authenticate(LIBSSH2_SESSION* session, const std::string& username)
	{
		// libssh2_userauth_list() issues an SSH "none" auth request first.
		// ptt/bbs-sshd accepts "none" immediately for "bbs" and "bbsu".
		libssh2_userauth_list(session, username.c_str(), static_cast<unsigned int>(username.size()));
		if (libssh2_userauth_authenticated(session))
			return true;

		// Fallback: ptt/bbs-sshd also accepts any password for "bbs" and "bbsu".
		const int rc = libssh2_userauth_password(session, username.c_str(), "");
		if (rc == 0 && libssh2_userauth_authenticated(session))
			return true;

		LogSshError("userauth", session, rc);
		return false;
	}

	void Run()
	{
		const std::string host(LPCTSTR(options_.address.Server()));
		const unsigned short port = options_.address.Port();
		const std::string username = options_.username.empty() ? "bbs" : options_.username;
		const std::string termType = SshHelpers::NormalizeTermType(options_.term_type);

		SOCKET sock = INVALID_SOCKET;
		LIBSSH2_SESSION* session = nullptr;
		LIBSSH2_CHANNEL* channel = nullptr;
		WSAEVENT socketEvent = WSA_INVALID_EVENT;

		auto cleanup = [&]() {
			if (socketEvent != WSA_INVALID_EVENT) {
				if (sock != INVALID_SOCKET)
					WSAEventSelect(sock, nullptr, 0);
				WSACloseEvent(socketEvent);
				socketEvent = WSA_INVALID_EVENT;
			}
			if (channel) {
				libssh2_session_set_blocking(session, 0);
				libssh2_channel_send_eof(channel);
				libssh2_channel_close(channel);
				libssh2_channel_free(channel);
				channel = nullptr;
			}
			if (session) {
				libssh2_session_set_blocking(session, 0);
				libssh2_session_disconnect(session, "PCMan disconnect");
				libssh2_session_free(session);
				session = nullptr;
			}
			SOCKET toClose = INVALID_SOCKET;
			{
				std::lock_guard<std::mutex> lock(sock_mu_);
				in_io_loop_ = false;
				toClose = sock_;
				sock_ = INVALID_SOCKET;
			}
			if (toClose != INVALID_SOCKET) {
				shutdown(toClose, SD_BOTH);
				closesocket(toClose);
			} else if (sock != INVALID_SOCKET) {
				closesocket(sock);
			}
			sock = INVALID_SOCKET;
		};

		sock = ConnectTcp(host, port);
		if (sock == INVALID_SOCKET || stop_requested_) {
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		session = libssh2_session_init();
		if (!session) {
			cleanup();
			state_ = SshState::CLOSED;
			NotifyConnect(false);
			return;
		}

		libssh2_session_banner_set(session, "SSH-2.0-PCMan");
		libssh2_session_set_timeout(session, kHandshakeTimeoutMs);
		libssh2_session_set_blocking(session, 1);

		int rc = libssh2_session_handshake(session, static_cast<libssh2_socket_t>(sock));
		if (rc != 0 || stop_requested_) {
			LogSshError("handshake", session, rc);
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		if (!VerifyHostKey(session, host, port) || stop_requested_) {
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		if (!Authenticate(session, username) || stop_requested_) {
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		channel = libssh2_channel_open_session(session);
		if (!channel || stop_requested_) {
			LogSshError("open_session", session, libssh2_session_last_errno(session));
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		rc = libssh2_channel_request_pty_ex(
			channel,
			termType.c_str(),
			static_cast<unsigned int>(termType.size()),
			nullptr,
			0,
			options_.cols,
			options_.rows,
			0,
			0);
		if (rc != 0 || stop_requested_) {
			LogSshError("request_pty", session, rc);
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		rc = libssh2_channel_shell(channel);
		if (rc != 0 || stop_requested_) {
			LogSshError("shell", session, rc);
			cleanup();
			state_ = SshState::CLOSED;
			if (!stop_requested_)
				NotifyConnect(false);
			return;
		}

		libssh2_keepalive_config(session, 1, 1);
		libssh2_session_set_blocking(session, 0);

		socketEvent = WSACreateEvent();
		if (socketEvent == WSA_INVALID_EVENT ||
			WSAEventSelect(sock, socketEvent, FD_READ | FD_WRITE | FD_CLOSE) != 0) {
			cleanup();
			state_ = SshState::CLOSED;
			NotifyConnect(false);
			return;
		}

		{
			std::lock_guard<std::mutex> lock(sock_mu_);
			in_io_loop_ = true;
		}

		{
			std::lock_guard<std::mutex> lock(callback_mu_);
			if (stop_requested_) {
				cleanup();
				return;
			}
			state_ = SshState::ESTABLISHED;
			connected_ = true;
		}
		NotifyConnect(true);

		char recvBuf[kReceiveBufferSize];
		std::vector<char> outBuf;
		size_t outOffset = 0;

		while (!stop_requested_) {
			// 1. Apply pending PTY resize if any.
			int resizeCols = 0;
			int resizeRows = 0;
			bool doResize = false;
			bool doKeepAlive = false;
			{
				std::lock_guard<std::mutex> lock(queue_mu_);
				if (has_pending_resize_) {
					resizeCols = pending_cols_;
					resizeRows = pending_rows_;
					doResize = true;
				}
				if (pending_keepalive_) {
					doKeepAlive = true;
				}
				if (outOffset == outBuf.size() && !send_queue_.empty()) {
					outBuf.assign(send_queue_.begin(), send_queue_.end());
					send_queue_.clear();
					outOffset = 0;
				}
			}

			if (doResize) {
				const int rrc = libssh2_channel_request_pty_size(channel, resizeCols, resizeRows);
				if (rrc == 0) {
					std::lock_guard<std::mutex> lock(queue_mu_);
					if (pending_cols_ == resizeCols && pending_rows_ == resizeRows)
						has_pending_resize_ = false;
				} else if (rrc != LIBSSH2_ERROR_EAGAIN) {
					LogSshError("pty_size", session, rrc);
					std::lock_guard<std::mutex> lock(queue_mu_);
					has_pending_resize_ = false;
				}
			}

			if (doKeepAlive) {
				int secondsToNext = 0;
				const int krc = libssh2_keepalive_send(session, &secondsToNext);
				if (krc == 0) {
					std::lock_guard<std::mutex> lock(queue_mu_);
					pending_keepalive_ = false;
				} else if (krc != LIBSSH2_ERROR_EAGAIN) {
					LogSshError("keepalive", session, krc);
					std::lock_guard<std::mutex> lock(queue_mu_);
					pending_keepalive_ = false;
				}
			}

			// 2. Write queued outgoing bytes.
			bool fatalError = false;
			while (outOffset < outBuf.size() && !stop_requested_) {
				const ssize_t written = libssh2_channel_write(
					channel,
					outBuf.data() + outOffset,
					outBuf.size() - outOffset);
				if (written > 0) {
					outOffset += static_cast<size_t>(written);
				} else if (written == LIBSSH2_ERROR_EAGAIN) {
					break;
				} else {
					LogSshError("channel_write", session, static_cast<int>(written));
					fatalError = true;
					break;
				}
			}
			if (fatalError)
				break;

			// 3. Read all available incoming bytes.
			bool remoteClosed = false;
			while (!stop_requested_) {
				const ssize_t nread = libssh2_channel_read(channel, recvBuf, sizeof(recvBuf));
				if (nread > 0) {
					if (delegate_ && !stop_requested_)
						delegate_->OnReceive(recvBuf, static_cast<size_t>(nread));
				} else if (nread == LIBSSH2_ERROR_EAGAIN) {
					break;
				} else if (nread == 0) {
					if (libssh2_channel_eof(channel))
						remoteClosed = true;
					break;
				} else {
					LogSshError("channel_read", session, static_cast<int>(nread));
					fatalError = true;
					break;
				}
			}
			if (fatalError || remoteClosed || libssh2_channel_eof(channel))
				break;

			// 4. Wait for socket readability/writability or a wakeup signal.
			WSAEVENT events[2] = { socketEvent, wakeup_event_ };
			const DWORD waitRc = WSAWaitForMultipleEvents(2, events, FALSE, kWaitTimeoutMs, FALSE);
			if (waitRc == WSA_WAIT_EVENT_0) {
				WSANETWORKEVENTS netEvents = {};
				if (WSAEnumNetworkEvents(sock, socketEvent, &netEvents) == 0) {
					if ((netEvents.lNetworkEvents & FD_CLOSE) &&
						!(netEvents.lNetworkEvents & FD_READ)) {
						// Drain any final bytes on next iteration before closing.
						const ssize_t nread = libssh2_channel_read(channel, recvBuf, sizeof(recvBuf));
						if (nread > 0 && delegate_ && !stop_requested_) {
							delegate_->OnReceive(recvBuf, static_cast<size_t>(nread));
						} else if (nread != LIBSSH2_ERROR_EAGAIN) {
							break;
						}
					}
				}
			} else if (waitRc == WSA_WAIT_EVENT_0 + 1) {
				WSAResetEvent(wakeup_event_);
			}
		}

		cleanup();
		state_ = SshState::CLOSED;
		NotifyClose();
	}

	SshConnectOptions options_;
	std::shared_ptr<CConnEventDelegate> delegate_;

	std::atomic<SshState> state_{ SshState::NEW };
	std::atomic<bool> stop_requested_{ false };
	std::atomic<bool> connected_{ false };

	std::mutex callback_mu_;
	bool connect_notified_ = false;
	bool close_notified_ = false;

	std::mutex sock_mu_;
	SOCKET sock_ = INVALID_SOCKET;
	bool in_io_loop_ = false;

	std::mutex queue_mu_;
	std::deque<char> send_queue_;
	bool has_pending_resize_ = false;
	int pending_cols_ = 80;
	int pending_rows_ = 24;
	bool pending_keepalive_ = false;

	WSAEVENT wakeup_event_ = WSA_INVALID_EVENT;
	std::thread worker_thread_;
};

} // namespace

std::shared_ptr<CConnIO> CreateSshConn(
	const SshConnectOptions& options,
	std::shared_ptr<CConnEventDelegate> delegate)
{
	return std::make_shared<CSshConnIO>(options, std::move(delegate));
}
