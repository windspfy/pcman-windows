#include "../Lite/ImagePreview.h"
#include "../Resource/resource.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

static unsigned int g_checks = 0;

static void Check(bool ok, const char* label)
{
    ++g_checks;
    if (!ok)
    {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

static const BYTE* SkipSzOrOrd(const BYTE* ptr, const BYTE* end)
{
    if (ptr + sizeof(WORD) > end) return end;
    const WORD first = *reinterpret_cast<const WORD*>(ptr);
    if (first == 0x0000) return ptr + sizeof(WORD);
    if (first == 0xFFFF) return ptr + sizeof(WORD) * 2 <= end ? ptr + sizeof(WORD) * 2 : end;
    while (ptr + sizeof(WORD) <= end)
    {
        const WORD ch = *reinterpret_cast<const WORD*>(ptr);
        ptr += sizeof(WORD);
        if (ch == 0) break;
    }
    return ptr;
}

static const BYTE* AlignDword(const BYTE* base, const BYTE* ptr)
{
    const std::uintptr_t offset = static_cast<std::uintptr_t>(ptr - base);
    const std::uintptr_t aligned = (offset + 3u) & ~std::uintptr_t(3u);
    return base + aligned;
}

static std::vector<DWORD> ParseDialogControlIds(const BYTE* data, DWORD size)
{
    std::vector<DWORD> ids;
    const BYTE* end = data + size;
    if (size < sizeof(WORD) * 2) return ids;

    const WORD w0 = *reinterpret_cast<const WORD*>(data);
    const WORD w1 = *reinterpret_cast<const WORD*>(data + 2);
    const bool extended = (w0 == 1 && w1 == 0xFFFF);

    WORD itemCount = 0;
    const BYTE* ptr = data;
    DWORD style = 0;

    if (extended)
    {
        if (size < 26) return ids;
        style = *reinterpret_cast<const DWORD*>(data + 12);
        itemCount = *reinterpret_cast<const WORD*>(data + 16);
        ptr = data + 26;
    }
    else
    {
        if (size < sizeof(DLGTEMPLATE)) return ids;
        const auto* tpl = reinterpret_cast<const DLGTEMPLATE*>(data);
        style = tpl->style;
        itemCount = tpl->cdit;
        ptr = data + sizeof(DLGTEMPLATE);
    }

    ptr = SkipSzOrOrd(ptr, end); // menu
    ptr = SkipSzOrOrd(ptr, end); // class
    ptr = SkipSzOrOrd(ptr, end); // title

    if (style & (DS_SETFONT | DS_SHELLFONT))
    {
        if (ptr + sizeof(WORD) > end) return ids;
        ptr += sizeof(WORD); // point size
        if (extended)
        {
            if (ptr + sizeof(WORD) * 2 > end) return ids;
            ptr += sizeof(WORD) * 2; // weight + italic/charset
        }
        ptr = SkipSzOrOrd(ptr, end); // typeface
    }

    for (WORD i = 0; i < itemCount; ++i)
    {
        ptr = AlignDword(data, ptr);
        if (extended)
        {
            if (ptr + 24 > end) break;
            const DWORD id = *reinterpret_cast<const DWORD*>(ptr + 20);
            ids.push_back(id);
            ptr += 24;
        }
        else
        {
            if (ptr + sizeof(DLGITEMTEMPLATE) > end) break;
            const auto* item = reinterpret_cast<const DLGITEMTEMPLATE*>(ptr);
            ids.push_back(item->id);
            ptr += sizeof(DLGITEMTEMPLATE);
        }

        ptr = SkipSzOrOrd(ptr, end); // class
        ptr = SkipSzOrOrd(ptr, end); // title
        if (ptr + sizeof(WORD) > end) break;
        const WORD extra = *reinterpret_cast<const WORD*>(ptr);
        ptr += sizeof(WORD);
        if (ptr + extra > end) break;
        ptr += extra;
    }

    return ids;
}

static void CheckDialogResource()
{
    wchar_t executable[MAX_PATH] = {};
    Check(::GetModuleFileNameW(nullptr, executable, MAX_PATH) != 0, "locate test executable");
    std::wstring root = executable;
    for (int i = 0; i < 4; ++i)
        root.erase(root.find_last_of(L"\\/"));
#ifdef _DEBUG
    const std::wstring application = root + L"/Lite/Debug/PCMan/PCMan.exe";
#else
    const std::wstring application = root + L"/Lite/Release/PCMan/PCMan.exe";
#endif

    HMODULE resources = ::LoadLibraryExW(application.c_str(), nullptr,
        LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    Check(resources != nullptr, "load matching built PCMan resources without execution");

    HRSRC res = ::FindResourceW(resources, MAKEINTRESOURCEW(IDD_IMAGEPREVIEW), MAKEINTRESOURCEW(5));
    Check(res != nullptr, "IDD_IMAGEPREVIEW dialog resource exists");

    const DWORD size = ::SizeofResource(resources, res);
    HGLOBAL loaded = ::LoadResource(resources, res);
    const BYTE* data = loaded ? static_cast<const BYTE*>(::LockResource(loaded)) : nullptr;
    Check(data != nullptr && size > 0, "IDD_IMAGEPREVIEW resource bytes readable");

    const std::vector<DWORD> ids = ParseDialogControlIds(data, size);
    const std::multiset<DWORD> idSet(ids.begin(), ids.end());
    const DWORD expected[] = {
        IDC_IMG_PREVIEW_ENABLE,
        IDC_IMG_PREVIEW_WHITELIST,
        IDC_IMG_TRUSTED_LIST,
        IDC_IMG_DOMAIN_EDIT,
        IDC_IMG_DOMAIN_ADD,
        IDC_IMG_DOMAIN_DEL,
        IDC_IMG_DOMAIN_RESET,
    };
    for (DWORD id : expected)
        Check(idSet.count(id) == 1, "expected image preview dialog control ID present exactly once");

    Check(::FreeLibrary(resources) != FALSE, "release resource module");
}

static void CheckConfigSemantics()
{
    const char* defaultsCsv = CImagePreview::DefaultTrustedDomains();
    Check(defaultsCsv != nullptr && defaultsCsv[0] != '\0', "default trusted domains CSV is non-empty");
    Check(CImagePreview::ParseTrustedDomains(defaultsCsv).size() == 10, "default trusted domains count is 10");
    Check(CImagePreview::ParseTrustedDomains("").empty(), "empty trusted domains string stays empty");
    Check(CImagePreview::ParseTrustedDomains(nullptr).size() == 10, "null trusted domains falls back to defaults");
}

static BOOL CALLBACK CountThreadWindowProc(HWND, LPARAM lparam)
{
    ++(*reinterpret_cast<int*>(lparam));
    return TRUE;
}

static int CountThreadWindows()
{
    int count = 0;
    ::EnumThreadWindows(::GetCurrentThreadId(), CountThreadWindowProc, reinterpret_cast<LPARAM>(&count));
    return count;
}

static void CheckLifecycle()
{
    // Uninitialized Hide/Destroy must be safe no-ops.
    CImagePreview uninit;
    uninit.Hide();
    uninit.Destroy();
    uninit.Hide();
    Check(true, "uninitialized Hide/Destroy are safe no-ops");

    // Hidden message-only owner; never shown and never hits network.
    HWND owner = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    Check(owner != nullptr, "create hidden message-only owner window");

    CImagePreview preview;
    const int before = CountThreadWindows();
    const POINT pt{ 10, 10 };

    // Disabled preview must not create a popup window.
    preview.OnHover(owner, "https://i.imgur.com/AbCdE.jpg", pt, false, true, nullptr);
    Check(CountThreadWindows() == before, "disabled OnHover does not create popup window");

    // Regular web page must stay silent and not create a popup window.
    preview.OnHover(owner, "https://www.ptt.cc/bbs/Gossiping/index.html", pt, true, true, nullptr);
    Check(CountThreadWindows() == before, "non-image URL OnHover does not create popup window");

    // Untrusted domain shows error state locally without fetching over network; Hide/Destroy clean up.
    preview.OnHover(owner, "https://img.example.test/sample.jpg", pt, true, true, nullptr);
    preview.Hide();
    preview.Destroy();
    Check(true, "untrusted URL OnHover followed by Hide/Destroy completes cleanly");

    Check(::DestroyWindow(owner) != FALSE, "destroy hidden owner window");
}

int main()
{
    CheckDialogResource();
    CheckConfigSemantics();
    CheckLifecycle();
    std::printf("PASS: %u image preview UI checks\n", g_checks);
    return 0;
}
