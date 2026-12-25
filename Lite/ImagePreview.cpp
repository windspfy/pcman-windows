#include "ImagePreview.h"

#include <shlwapi.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <thread>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winhttp.lib")

namespace {

constexpr UINT kMsgPreviewReady = WM_APP + 1;
constexpr size_t kMaxDownloadBytes = 10 * 1024 * 1024;
constexpr size_t kMaxCacheItems = 100;
constexpr size_t kMaxCacheBytes = 32 * 1024 * 1024;
constexpr UINT kMaxDecodeWidth = 1280;
constexpr UINT kMaxDecodeHeight = 960;
constexpr UINT kMaxImageDimension = 8192;
constexpr char kWindowClass[] = "PCManImagePreview";

struct PreviewPayload
{
	std::string url;
	std::shared_ptr<CImagePreview::DecodedImage> image;
	std::wstring error_reason;
};

constexpr char kDefaultTrustedDomains[] =
	"imgur.com,imgtok.com,meee.com.tw,duk.tw,upload.cc,ibb.co,imgbb.com,postimg.cc,twimg.com,gyazo.com";

bool StartsWithNoCase(const std::string& s, const char* prefix)
{
	const size_t n = std::strlen(prefix);
	if (s.size() < n)
		return false;
	return _strnicmp(s.c_str(), prefix, n) == 0;
}

bool EndsWithNoCase(const std::string& s, const char* suffix)
{
	const size_t n = std::strlen(suffix);
	if (s.size() < n)
		return false;
	return _stricmp(s.c_str() + (s.size() - n), suffix) == 0;
}

bool HasImageExt(const std::string& s)
{
	static constexpr const char* kExts[] = { ".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp" };
	for (const char* ext : kExts)
	{
		if (EndsWithNoCase(s, ext))
			return true;
	}
	return false;
}

bool HasUserInfoInAuthority(const std::string& url)
{
	const size_t scheme_end = url.find("://");
	if (scheme_end == std::string::npos)
		return false;
	const size_t auth_start = scheme_end + 3;
	const size_t auth_end = url.find_first_of("/?#", auth_start);
	const size_t at_pos = url.find('@', auth_start);
	return at_pos != std::string::npos && (auth_end == std::string::npos || at_pos < auth_end);
}

std::string ExtractHost(const std::string& url)
{
	const size_t scheme_end = url.find("://");
	if (scheme_end == std::string::npos)
		return {};
	const size_t host_start = scheme_end + 3;
	const size_t host_end = url.find_first_of("/?#", host_start);
	std::string host = (host_end == std::string::npos)
		? url.substr(host_start)
		: url.substr(host_start, host_end - host_start);
	const size_t port_pos = host.find(':');
	if (port_pos != std::string::npos)
		host.resize(port_pos);
	return host;
}

// Mirrors ptt-term's INITIAL_TRUSTED_IMAGE_DOMAINS and isTrustedImageDomain() in src/plugins/media_previewer/image_preview_util.js.
bool IsTrustedImageDomain(const std::string& host, const std::vector<std::string>& trusted_domains)
{
	if (host.empty())
		return false;

	for (const std::string& domain : trusted_domains)
	{
		const size_t dlen = domain.size();
		if (host.size() == dlen && _stricmp(host.c_str(), domain.c_str()) == 0)
			return true;
		if (host.size() > dlen + 1 &&
			host[host.size() - dlen - 1] == '.' &&
			_stricmp(host.c_str() + (host.size() - dlen), domain.c_str()) == 0)
		{
			return true;
		}
	}
	return false;
}

std::wstring Utf8ToWide(const std::string& s)
{
	if (s.empty())
		return {};
	const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], len);
	return out;
}

std::vector<BYTE> DownloadImageBytes(
	const std::string& url,
	const std::shared_ptr<CImagePreview::SharedState>& state,
	std::wstring& out_error)
{
	out_error.clear();
	const std::wstring wurl = Utf8ToWide(url);
	if (wurl.empty())
	{
		out_error = L"無效網址";
		return {};
	}

	URL_COMPONENTS uc{};
	uc.dwStructSize = sizeof(uc);
	uc.dwHostNameLength = static_cast<DWORD>(-1);
	uc.dwUrlPathLength = static_cast<DWORD>(-1);
	uc.dwExtraInfoLength = static_cast<DWORD>(-1);
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc) || uc.dwHostNameLength == 0)
	{
		out_error = L"無效網址";
		return {};
	}

	const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
	std::wstring path(uc.lpszUrlPath ? uc.lpszUrlPath : L"/", uc.dwUrlPathLength ? uc.dwUrlPathLength : 1);
	if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0)
		path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);

	// Fall back to default proxy on systems where automatic proxy is unsupported (e.g. Win7).
	HINTERNET session = WinHttpOpen(L"PCMan/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session)
	{
		session = WinHttpOpen(L"PCMan/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	}
	if (!session)
		return {};

	struct InternetCloser
	{
		HINTERNET h = nullptr;
		~InternetCloser() { if (h) WinHttpCloseHandle(h); }
	};
	InternetCloser session_guard{session};

	WinHttpSetTimeouts(session, 5000, 5000, 5000, 10000);

	HINTERNET conn = WinHttpConnect(session, host.c_str(), uc.nPort, 0);
	if (!conn)
		return {};
	InternetCloser conn_guard{conn};

	const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
	// Omit Referer to avoid hotlink 403 blocks from hosts such as Imgur.
	HINTERNET req = WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr,
		WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!req)
		return {};
	InternetCloser req_guard{req};

	if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
		!WinHttpReceiveResponse(req, nullptr))
	{
		out_error = L"連線失敗或逾時";
		return {};
	}

	DWORD status = 0;
	DWORD status_size = sizeof(status);
	if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
		WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
		status < 200 || status >= 300)
	{
		out_error = status ? (L"HTTP " + std::to_wstring(status)) : L"連線失敗";
		return {};
	}

	wchar_t ctype[128]{};
	DWORD ctype_size = sizeof(ctype);
	if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
		ctype, &ctype_size, WINHTTP_NO_HEADER_INDEX))
	{
		if (_wcsnicmp(ctype, L"image/", 6) != 0)
		{
			out_error = L"回應非圖片內容";
			return {};
		}
	}

	std::vector<BYTE> data;
	DWORD avail = 0;
	while (WinHttpQueryDataAvailable(req, &avail) && avail > 0)
	{
		if (!state->alive.load())
			return {};
		if (data.size() + avail > kMaxDownloadBytes)
		{
			out_error = L"圖片超過 10 MB 上限";
			return {};
		}

		const size_t offset = data.size();
		data.resize(offset + avail);
		DWORD read = 0;
		if (!WinHttpReadData(req, data.data() + offset, avail, &read))
			return {};
		data.resize(offset + read);
	}
	return data;
}

std::shared_ptr<CImagePreview::DecodedImage> DecodeWithWic(const std::vector<BYTE>& bytes)
{
	using Microsoft::WRL::ComPtr;

	if (bytes.empty())
		return nullptr;

	const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool should_uninit = SUCCEEDED(com_hr);

	struct ComUninit
	{
		bool active;
		~ComUninit() { if (active) CoUninitialize(); }
	} uninit_guard{should_uninit};

	ComPtr<IStream> stream;
	stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
	if (!stream)
		return nullptr;

	ComPtr<IWICImagingFactory> factory;
	if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&factory))))
	{
		return nullptr;
	}

	ComPtr<IWICBitmapDecoder> decoder;
	if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
		WICDecodeMetadataCacheOnDemand, &decoder)))
	{
		return nullptr;
	}

	ComPtr<IWICBitmapFrameDecode> frame;
	if (FAILED(decoder->GetFrame(0, &frame)))
		return nullptr;

	UINT w = 0, h = 0;
	if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 ||
		w > kMaxImageDimension || h > kMaxImageDimension)
	{
		return nullptr;
	}

	// Downscale oversized images during WIC decode to bound cached BGRA memory.
	IWICBitmapSource* source = frame.Get();
	ComPtr<IWICBitmapScaler> scaler;
	if (w > kMaxDecodeWidth || h > kMaxDecodeHeight)
	{
		const double sx = static_cast<double>(kMaxDecodeWidth) / w;
		const double sy = static_cast<double>(kMaxDecodeHeight) / h;
		const double scale = (std::min)(sx, sy);
		const UINT dst_w = (std::max)(1u, static_cast<UINT>(w * scale));
		const UINT dst_h = (std::max)(1u, static_cast<UINT>(h * scale));
		if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
			SUCCEEDED(scaler->Initialize(frame.Get(), dst_w, dst_h, WICBitmapInterpolationModeFant)))
		{
			source = scaler.Get();
			w = dst_w;
			h = dst_h;
		}
	}

	ComPtr<IWICBitmapSource> converted;
	if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &converted)))
		return nullptr;

	auto img = std::make_shared<CImagePreview::DecodedImage>();
	img->width = static_cast<int>(w);
	img->height = static_cast<int>(h);
	const UINT stride = w * 4;
	img->bgra.resize(static_cast<size_t>(stride) * h);
	if (FAILED(converted->CopyPixels(nullptr, stride, static_cast<UINT>(img->bgra.size()), img->bgra.data())))
		return nullptr;

	// Composite premultiplied alpha onto solid white so StretchDIBits handles transparent PNGs cleanly.
	for (size_t i = 0; i < img->bgra.size(); i += 4)
	{
		const BYTE a = img->bgra[i + 3];
		if (a < 255)
		{
			const BYTE inv = static_cast<BYTE>(255 - a);
			img->bgra[i + 0] = static_cast<BYTE>(img->bgra[i + 0] + inv);
			img->bgra[i + 1] = static_cast<BYTE>(img->bgra[i + 1] + inv);
			img->bgra[i + 2] = static_cast<BYTE>(img->bgra[i + 2] + inv);
			img->bgra[i + 3] = 255;
		}
	}

	return img;
}

RECT GetAnchorWorkArea(HWND owner, POINT& in_out_pt)
{
	ClientToScreen(owner, &in_out_pt);
	HMONITOR mon = MonitorFromPoint(in_out_pt, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi{sizeof(mi)};
	GetMonitorInfo(mon, &mi);
	return mi.rcWork;
}

void ShowPopupAt(HWND popup, POINT anchor, const RECT& wa, int client_w, int client_h)
{
	RECT rc{0, 0, client_w, client_h};
	AdjustWindowRectEx(&rc, WS_POPUP | WS_BORDER, FALSE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
	const int win_w = rc.right - rc.left;
	const int win_h = rc.bottom - rc.top;

	// Place to the right or left of the cursor and vertically centered to avoid covering the link.
	// Mirrors ptt-term's getLeft() and getTop() in src/plugins/media_previewer/image_preview_util.js.
	int x = anchor.x + 20;
	if (x + win_w > wa.right - 20)
		x = (std::max)(static_cast<int>(wa.left + 20), static_cast<int>(anchor.x - 20 - win_w));

	const int max_y = (std::max)(static_cast<int>(wa.top + 20), static_cast<int>(wa.bottom - 20 - win_h));
	int y = anchor.y - win_h / 2;
	if (y < wa.top + 20)
		y = wa.top + 20;
	if (y > max_y)
		y = max_y;

	SetWindowPos(popup, HWND_TOPMOST, x, y, win_w, win_h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	InvalidateRect(popup, nullptr, FALSE);
}

} // namespace

CImagePreview::CImagePreview()
	: state_(std::make_shared<SharedState>())
{
}

CImagePreview::~CImagePreview()
{
	Destroy();
}

void CImagePreview::EnsureWindow(HWND owner)
{
	owner_ = owner;
	if (popup_ && IsWindow(popup_))
		return;

	HINSTANCE inst = GetModuleHandle(nullptr);
	WNDCLASSEXA wc{};
	if (!GetClassInfoExA(inst, kWindowClass, &wc))
	{
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = &CImagePreview::WndProc;
		wc.hInstance = inst;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.lpszClassName = kWindowClass;
		RegisterClassExA(&wc);
	}

	// WS_EX_TRANSPARENT | WS_EX_LAYERED mirrors CSS pointer-events: none so oversized popups
	// overlapping the cursor never trigger WM_MOUSELEAVE flicker on the owner view.
	popup_ = CreateWindowExA(
		WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
		kWindowClass,
		"",
		WS_POPUP | WS_BORDER,
		0, 0, 0, 0,
		owner,
		nullptr,
		inst,
		this);
	if (popup_)
		SetLayeredWindowAttributes(popup_, 0, 255, LWA_ALPHA);
}

const char* CImagePreview::DefaultTrustedDomains()
{
	return kDefaultTrustedDomains;
}

std::string CImagePreview::NormalizeDomain(const char* raw)
{
	if (!raw || !*raw)
		return {};

	std::string s(raw);
	size_t first = 0;
	while (first < s.size() && std::isspace(static_cast<unsigned char>(s[first])))
		++first;
	size_t last = s.size();
	while (last > first && std::isspace(static_cast<unsigned char>(s[last - 1])))
		--last;
	s = s.substr(first, last - first);
	if (s.empty())
		return {};

	const size_t scheme = s.find("://");
	if (scheme != std::string::npos)
		s = s.substr(scheme + 3);
	const size_t auth_end = s.find_first_of("/?#");
	if (auth_end != std::string::npos)
		s.resize(auth_end);
	const size_t at_pos = s.rfind('@');
	if (at_pos != std::string::npos)
		s = s.substr(at_pos + 1);
	const size_t port_pos = s.find(':');
	if (port_pos != std::string::npos)
		s.resize(port_pos);
	while (!s.empty() && s.front() == '.')
		s.erase(s.begin());
	while (!s.empty() && s.back() == '.')
		s.pop_back();
	for (char& ch : s)
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	return s;
}

std::vector<std::string> CImagePreview::ParseTrustedDomains(const char* raw_domains)
{
	std::vector<std::string> result;
	const std::string src = (raw_domains != nullptr) ? raw_domains : kDefaultTrustedDomains;
	size_t i = 0;
	while (i < src.size())
	{
		while (i < src.size() && (src[i] == ',' || std::isspace(static_cast<unsigned char>(src[i]))))
			++i;
		if (i >= src.size())
			break;
		size_t j = i;
		while (j < src.size() && src[j] != ',' && !std::isspace(static_cast<unsigned char>(src[j])))
			++j;
		std::string d = NormalizeDomain(src.substr(i, j - i).c_str());
		if (!d.empty())
			result.push_back(std::move(d));
		i = j;
	}
	return result;
}

// Restrict pre-fetch requests to trusted image domains and known URL patterns.
// Mirrors ptt-term's resolveImageUrl() in src/plugins/media_previewer/image_preview_util.js.
CImagePreview::ResolveResult CImagePreview::ResolveImageUrl(
	const char* raw_url, bool whitelist_only, const char* trusted_domains_raw)
{
	if (!raw_url || !*raw_url)
		return {};

	std::string url(raw_url);
	while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back())))
		url.pop_back();

	if (!StartsWithNoCase(url, "http://") && !StartsWithNoCase(url, "https://"))
		return {};

	const size_t scheme_end = url.find("://") + 3;
	const size_t path_pos = url.find('/', scheme_end);
	const size_t q_pos = url.find_first_of("?#");
	const size_t hash_pos = url.find('#');
	const std::string base = (q_pos == std::string::npos) ? url : url.substr(0, q_pos);
	const std::string no_hash = (hash_pos == std::string::npos) ? url : url.substr(0, hash_pos);

	const bool has_image_ext = HasImageExt(base) || HasImageExt(no_hash);

	// Reject userinfo (@) in authority to prevent trusted-domain bypasses like https://trusted:x@evil.example/a.jpg.
	if (HasUserInfoInAuthority(url))
	{
		if (has_image_ext)
			return {{}, L"不支援含 @ 驗證資訊的網址"};
		return {};
	}

	const std::string host = ExtractHost(url);
	if (host.empty())
		return {};

	const std::vector<std::string> trusted = ParseTrustedDomains(trusted_domains_raw);
	const bool is_trusted = IsTrustedImageDomain(host, trusted);
	if (whitelist_only && !is_trusted)
	{
		if (has_image_ext)
			return {{}, L"網域不在信任清單"};
		return {};
	}

	if ((_stricmp(host.c_str(), "imgur.com") == 0 ||
		_stricmp(host.c_str(), "i.imgur.com") == 0 ||
		_stricmp(host.c_str(), "m.imgur.com") == 0) &&
		path_pos != std::string::npos)
	{
		std::string path = base.substr(path_pos + 1);
		if (StartsWithNoCase(path, "gallery/"))
			path.erase(0, 8);
		else if (StartsWithNoCase(path, "a/"))
			path.erase(0, 2);

		if (!path.empty() && path.find('/') == std::string::npos)
		{
			std::string id = path;
			std::string ext = "jpg";
			const size_t dot = path.find('.');
			if (dot != std::string::npos)
			{
				if (!HasImageExt(path) || path.find('.', dot + 1) != std::string::npos)
					return {{}, L"不支援此 Imgur 連結格式"};
				id = path.substr(0, dot);
				ext = path.substr(dot + 1);
			}
			const bool alnum_id = !id.empty() && std::all_of(id.begin(), id.end(),
				[](unsigned char c) { return std::isalnum(c) != 0; });
			if (alnum_id)
				return {"https://i.imgur.com/" + id + "." + ext, L""};
		}
		return {{}, L"不支援此 Imgur 連結格式"};
	}

	if (_stricmp(host.c_str(), "pbs.twimg.com") == 0 &&
		path_pos != std::string::npos &&
		StartsWithNoCase(url.substr(path_pos), "/media/"))
	{
		return {url, L""};
	}

	if (has_image_ext)
		return {url, L""};

	if (is_trusted)
		return {{}, L"非直接圖片網址"};

	return {};
}

void CImagePreview::OnHover(HWND owner, const char* url, POINT client_pt,
	bool enabled, bool whitelist_only, const char* trusted_domains)
{
	client_pt_ = client_pt;
	if (!enabled || !url || !*url)
	{
		Hide();
		return;
	}

	const ResolveResult res = ResolveImageUrl(url, whitelist_only, trusted_domains);
	if (res.url.empty() && res.error_reason.empty())
	{
		Hide();
		return;
	}

	const std::string raw_str(url);
	if ((!res.url.empty() && (res.url == pending_url_ || res.url == active_url_)) ||
		(res.url.empty() && raw_str == pending_raw_url_))
	{
		return;
	}

	EnsureWindow(owner);
	if (!popup_)
		return;

	pending_raw_url_ = raw_str;
	pending_url_ = res.url;
	pending_error_ = res.error_reason;
	active_url_.clear();
	error_reason_.clear();
	StartFetch();
}

void CImagePreview::Hide()
{
	pending_url_.clear();
	pending_raw_url_.clear();
	pending_error_.clear();
	error_reason_.clear();
	active_url_.clear();
	status_host_.clear();
	preview_state_ = PreviewState::Hidden;
	current_image_.reset();
	if (popup_ && IsWindow(popup_))
		ShowWindow(popup_, SW_HIDE);
}

void CImagePreview::Destroy()
{
	state_->alive.store(false);
	Hide();
	if (popup_ && IsWindow(popup_))
		DestroyWindow(popup_);
	popup_ = nullptr;
	owner_ = nullptr;
}

void CImagePreview::StartFetch()
{
	if (!popup_ || !IsWindow(popup_))
		return;

	if (!pending_error_.empty())
	{
		status_host_ = (pending_raw_url_.find("://") != std::string::npos)
			? NormalizeDomain(pending_raw_url_.c_str())
			: std::string{};
		error_reason_ = pending_error_;
		ShowStatusPopup(PreviewState::Error);
		return;
	}

	if (pending_url_.empty())
		return;

	const std::string url = pending_url_;

	std::shared_ptr<std::vector<BYTE>> cached_bytes;
	bool already_inflight = false;
	{
		std::lock_guard<std::mutex> lock(state_->cache_mutex);
		const auto it = std::find_if(state_->cache.begin(), state_->cache.end(),
			[&url](const auto& entry) { return entry.first == url; });
		if (it != state_->cache.end())
		{
			cached_bytes = it->second;
			auto entry = std::move(*it);
			state_->cache.erase(it);
			state_->cache.push_back(std::move(entry));
		}
		else
		{
			already_inflight = !state_->inflight.insert(url).second;
		}
	}

	if (cached_bytes)
	{
		std::shared_ptr<DecodedImage> img = DecodeWithWic(*cached_bytes);
		if (img)
		{
			active_url_ = url;
			ShowImage(img);
			return;
		}
	}

	status_host_ = ExtractHost(url);
	error_reason_.clear();
	ShowStatusPopup(PreviewState::Loading);

	if (already_inflight)
		return;

	std::shared_ptr<SharedState> state = state_;
	HWND popup = popup_;
	std::thread([state, url, popup]() {
		std::shared_ptr<DecodedImage> img;
		std::vector<BYTE> bytes;
		std::wstring err;
		if (state->alive.load())
		{
			bytes = DownloadImageBytes(url, state, err);
			if (!bytes.empty() && state->alive.load())
			{
				img = DecodeWithWic(bytes);
				if (!img && err.empty())
					err = L"圖片格式無法解碼";
			}
			else if (bytes.empty() && err.empty())
			{
				err = L"連線失敗或逾時";
			}
		}

		{
			std::lock_guard<std::mutex> lock(state->cache_mutex);
			state->inflight.erase(url);
			if (img && !bytes.empty() && state->alive.load())
			{
				auto raw = std::make_shared<std::vector<BYTE>>(std::move(bytes));
				state->cache.emplace_back(url, std::move(raw));
				size_t total_bytes = 0;
				for (const auto& entry : state->cache)
					total_bytes += entry.second->size();
				while (state->cache.size() > 1 &&
					(state->cache.size() > kMaxCacheItems || total_bytes > kMaxCacheBytes))
				{
					total_bytes -= state->cache.front().second->size();
					state->cache.pop_front();
				}
			}
		}

		if (!state->alive.load())
			return;

		auto* payload = new PreviewPayload{url, std::move(img), std::move(err)};
		if (!IsWindow(popup) || !PostMessage(popup, kMsgPreviewReady, 0, reinterpret_cast<LPARAM>(payload)))
			delete payload;
	}).detach();
}

// Mirrors ptt-term's ImagePreviewer.OnHover loading/failed status labels in src/plugins/media_previewer/ImagePreviewer.js.
std::wstring CImagePreview::StatusText() const
{
	std::wstring text = (preview_state_ == PreviewState::Error)
		? L"無法載入圖片預覽"
		: L"載入圖片中...";
	if (preview_state_ == PreviewState::Error && !error_reason_.empty())
	{
		text += L"：";
		text += error_reason_;
	}
	if (!status_host_.empty())
	{
		text += L" (";
		text += Utf8ToWide(status_host_);
		text += L")";
	}
	return text;
}

void CImagePreview::ShowStatusPopup(PreviewState state)
{
	if (!popup_ || !owner_ || !IsWindow(popup_))
		return;

	preview_state_ = state;
	current_image_.reset();

	const std::wstring text = StatusText();
	RECT calc{0, 0, 0, 0};
	HDC hdc = GetDC(popup_);
	if (hdc)
	{
		HFONT old_font = reinterpret_cast<HFONT>(SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT)));
		DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &calc, DT_CALCRECT | DT_SINGLELINE);
		SelectObject(hdc, old_font);
		ReleaseDC(popup_, hdc);
	}

	const int w = (std::max)(130, static_cast<int>(calc.right - calc.left) + 24);
	const int h = (std::max)(30, static_cast<int>(calc.bottom - calc.top) + 14);
	POINT anchor = client_pt_;
	const RECT wa = GetAnchorWorkArea(owner_, anchor);
	ShowPopupAt(popup_, anchor, wa, w, h);
}

void CImagePreview::ShowImage(const std::shared_ptr<DecodedImage>& img)
{
	if (!img || !popup_ || !owner_ || !IsWindow(popup_))
		return;

	preview_state_ = PreviewState::Image;
	current_image_ = img;

	POINT anchor = client_pt_;
	const RECT wa = GetAnchorWorkArea(owner_, anchor);

	// Cap preview dimensions to 90% width x 80% height of the terminal viewport (clamped to monitor work area).
	// Mirrors ptt-term's getImageRenderedSize() in src/plugins/media_previewer/image_preview_util.js.
	RECT owner_rc{};
	GetClientRect(owner_, &owner_rc);
	const int view_w = owner_rc.right - owner_rc.left;
	const int view_h = owner_rc.bottom - owner_rc.top;
	const int wa_max_w = (std::max)(160, static_cast<int>(wa.right - wa.left - 40));
	const int wa_max_h = (std::max)(160, static_cast<int>(wa.bottom - wa.top - 40));
	const int max_w = (std::min)(wa_max_w, (std::max)(320, view_w * 90 / 100));
	const int max_h = (std::min)(wa_max_h, (std::max)(240, view_h * 80 / 100));

	int draw_w = img->width;
	int draw_h = img->height;
	if (draw_w > max_w || draw_h > max_h)
	{
		const double sx = static_cast<double>(max_w) / draw_w;
		const double sy = static_cast<double>(max_h) / draw_h;
		const double scale = (std::min)(sx, sy);
		draw_w = (std::max)(1, static_cast<int>(draw_w * scale));
		draw_h = (std::max)(1, static_cast<int>(draw_h * scale));
	}

	ShowPopupAt(popup_, anchor, wa, draw_w, draw_h);
}

LRESULT CALLBACK CImagePreview::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
	if (msg == WM_NCCREATE)
	{
		auto* cs = reinterpret_cast<CREATESTRUCTA*>(lparam);
		SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
		return DefWindowProcA(hwnd, msg, wparam, lparam);
	}

	auto* self = reinterpret_cast<CImagePreview*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
	switch (msg)
	{
	case kMsgPreviewReady:
	{
		auto* payload = reinterpret_cast<PreviewPayload*>(lparam);
		if (self && payload &&
			self->state_->alive.load() &&
			self->pending_url_ == payload->url)
		{
			if (payload->image)
			{
				self->active_url_ = payload->url;
				self->ShowImage(payload->image);
			}
			else
			{
				self->status_host_ = ExtractHost(payload->url);
				self->error_reason_ = payload->error_reason;
				self->ShowStatusPopup(PreviewState::Error);
			}
		}
		delete payload;
		return 0;
	}

	case WM_NCHITTEST:
		return HTTRANSPARENT;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint(hwnd, &ps);
		if (self && (self->preview_state_ == PreviewState::Loading ||
			self->preview_state_ == PreviewState::Error))
		{
			RECT client{};
			GetClientRect(hwnd, &client);
			HBRUSH bg = CreateSolidBrush(RGB(32, 32, 32));
			FillRect(hdc, &client, bg);
			DeleteObject(bg);
			HFONT old_font = reinterpret_cast<HFONT>(SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT)));
			SetBkMode(hdc, TRANSPARENT);
			const bool is_err = (self->preview_state_ == PreviewState::Error);
			SetTextColor(hdc, is_err ? RGB(255, 140, 140) : RGB(240, 240, 240));
			const std::wstring text = self->StatusText();
			DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()),
				&client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			SelectObject(hdc, old_font);
		}
		else if (self && self->preview_state_ == PreviewState::Image &&
			self->current_image_ && !self->current_image_->bgra.empty())
		{
			RECT client{};
			GetClientRect(hwnd, &client);

			BITMAPINFO bmi{};
			bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bmi.bmiHeader.biWidth = self->current_image_->width;
			bmi.bmiHeader.biHeight = -self->current_image_->height; // top-down
			bmi.bmiHeader.biPlanes = 1;
			bmi.bmiHeader.biBitCount = 32;
			bmi.bmiHeader.biCompression = BI_RGB;

			SetStretchBltMode(hdc, HALFTONE);
			SetBrushOrgEx(hdc, 0, 0, nullptr);
			StretchDIBits(
				hdc,
				0, 0, client.right - client.left, client.bottom - client.top,
				0, 0, self->current_image_->width, self->current_image_->height,
				self->current_image_->bgra.data(),
				&bmi,
				DIB_RGB_COLORS,
				SRCCOPY);
		}
		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_NCDESTROY:
		SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
		break;
	}

	return DefWindowProcA(hwnd, msg, wparam, lparam);
}
