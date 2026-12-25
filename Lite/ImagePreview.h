#pragma once

#include <windows.h>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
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
		std::mutex cache_mutex;
		std::deque<std::pair<std::string, std::shared_ptr<std::vector<BYTE>>>> cache;
		std::unordered_set<std::string> inflight;
	};

	struct ResolveResult
	{
		std::string url;
		std::wstring error_reason;
	};

	CImagePreview();
	~CImagePreview();

	CImagePreview(const CImagePreview&) = delete;
	CImagePreview& operator=(const CImagePreview&) = delete;

	static const char* DefaultTrustedDomains();
	static std::string NormalizeDomain(const char* raw);
	static std::vector<std::string> ParseTrustedDomains(const char* raw_domains);
	static ResolveResult ResolveImageUrl(const char* raw_url, bool whitelist_only, const char* trusted_domains);

	// All public methods must be called on the UI thread owning |owner|.
	// The popup window is created lazily only when |enabled| is true and hovering a valid image URL.
	void OnHover(HWND owner, const char* url, POINT client_pt,
		bool enabled, bool whitelist_only, const char* trusted_domains);
	// Safe no-op when hidden or never initialized; call unconditionally even if preview was later disabled.
	void Hide();
	// Safe no-op when never initialized; call unconditionally on owner teardown to stop in-flight fetches.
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
