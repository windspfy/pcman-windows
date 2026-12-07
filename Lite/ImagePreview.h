#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Win32/WIC/WinHTTP hover image preview; no external runtime dependencies.
class CImagePreview
{
public:
	struct DecodedImage
	{
		int width = 0;
		int height = 0;
		std::vector<BYTE> bgra; // top-down 32bpp BGRA premultiplied-composited on white
	};

	// Held via shared_ptr by detached fetch threads so owner destruction cannot dangle.
	struct SharedState
	{
		std::atomic<bool> alive{true};
		std::atomic<uint64_t> generation{0};
		std::mutex cache_mutex;
		std::deque<std::pair<std::string, std::shared_ptr<DecodedImage>>> cache;
	};

	CImagePreview();
	~CImagePreview();

	CImagePreview(const CImagePreview&) = delete;
	CImagePreview& operator=(const CImagePreview&) = delete;

	static const char* DefaultTrustedDomains();
	static std::string NormalizeDomain(const char* raw);

	// All public methods must be called on the UI thread owning |owner|.
	void OnHover(HWND owner, const char* url, POINT client_pt,
		bool enabled, bool whitelist_only, const char* trusted_domains);
	void Hide();
	void Destroy();

private:
	enum class PreviewState
	{
		Hidden,
		Loading,
		Error,
		Image
	};

	static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	void EnsureWindow(HWND owner);
	void StartFetch();
	void PositionAndShowPopup(int client_w, int client_h);
	void ShowStatusPopup(PreviewState state);
	void ShowImage(const std::shared_ptr<DecodedImage>& img);
	std::wstring StatusText() const;

	HWND owner_ = nullptr;
	HWND popup_ = nullptr;
	std::string pending_url_;
	std::string active_url_;
	std::string pending_raw_url_;
	std::wstring pending_error_;
	std::wstring error_reason_;
	std::string status_host_;
	POINT client_pt_{};
	PreviewState preview_state_ = PreviewState::Hidden;
	std::shared_ptr<DecodedImage> current_image_;
	std::shared_ptr<SharedState> state_;
};
