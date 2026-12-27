#include "../Lite/ImagePreview.h"
#include <cstdio>
#include <cstdlib>

int RunImagePreviewTests()
{
    unsigned int checks = 0;
    const auto check = [&checks](bool ok, const char* label) {
        ++checks;
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n", label); std::exit(1); }
    };

    const auto defaults = CImagePreview::ParseTrustedDomains(nullptr);
    check(defaults.size() == 10, "default trusted domain count");
    check(CImagePreview::ParseTrustedDomains("").empty(), "empty trusted domain list stays empty");
    check(CImagePreview::ParseTrustedDomains(" , \t ").empty(), "whitespace-only trusted list stays empty");

    check(CImagePreview::NormalizeDomain("https://IMG.Example.TEST/sample.jpg") == "img.example.test", "normalize full URL");
    check(CImagePreview::NormalizeDomain(" .Imgur.COM:443 ") == "imgur.com", "normalize host with port and dots");

    const auto bypass1 = CImagePreview::ResolveImageUrl("https://test.loca.t:x@evil.example/a.jpg", true, "test.loca.t");
    check(bypass1.url.empty() && !bypass1.error_reason.empty(), "reject @ userinfo bypass with custom domain");

    const auto bypass2 = CImagePreview::ResolveImageUrl("https://imgur.com:x@evil.example/a.jpg", true, nullptr);
    check(bypass2.url.empty() && !bypass2.error_reason.empty(), "reject @ userinfo bypass with default domain");

    const auto bypass3 = CImagePreview::ResolveImageUrl("https://imgur.com@evil.example/a.png", false, "");
    check(bypass3.url.empty() && !bypass3.error_reason.empty(), "reject @ userinfo bypass even when whitelist is off");

    const auto blocked = CImagePreview::ResolveImageUrl("https://img.example.test/sample.jpg", true, nullptr);
    check(blocked.url.empty() && !blocked.error_reason.empty(), "untrusted image domain blocked with reason");

    const auto allowedCustom = CImagePreview::ResolveImageUrl("https://img.example.test/sample.jpg", true, "example.test");
    check(allowedCustom.url == "https://img.example.test/sample.jpg" && allowedCustom.error_reason.empty(),
        "subdomain matches custom trusted domain");

    const auto emptyWhitelistBlocked = CImagePreview::ResolveImageUrl("https://i.imgur.com/AbCdE.jpg", true, "");
    check(emptyWhitelistBlocked.url.empty() && !emptyWhitelistBlocked.error_reason.empty(),
        "empty whitelist blocks even default domains");

    const auto whitelistOff = CImagePreview::ResolveImageUrl("https://img.example.test/sample.jpg", false, "");
    check(whitelistOff.url == "https://img.example.test/sample.jpg" && whitelistOff.error_reason.empty(),
        "whitelist off allows direct image extension on any host");

    const auto imgurSingle = CImagePreview::ResolveImageUrl("https://imgur.com/AbCdE", true, nullptr);
    check(imgurSingle.url == "https://i.imgur.com/AbCdE.jpg", "imgur single id resolves to i.imgur.com .jpg");

    const auto imgurGallery = CImagePreview::ResolveImageUrl("https://imgur.com/gallery/AbCdE.png", true, nullptr);
    check(imgurGallery.url == "https://i.imgur.com/AbCdE.png", "imgur gallery preserves allowed ext");

    const auto imgurBadExt = CImagePreview::ResolveImageUrl("https://i.imgur.com/AbCdE.mp4", true, nullptr);
    check(imgurBadExt.url.empty() && !imgurBadExt.error_reason.empty(), "imgur non-image ext rejected");

    const auto twitterMedia = CImagePreview::ResolveImageUrl(
        "https://pbs.twimg.com/media/AbCdE?format=jpg&name=large", true, nullptr);
    check(twitterMedia.url == "https://pbs.twimg.com/media/AbCdE?format=jpg&name=large", "pbs.twimg.com/media allowed");

    const auto webPage = CImagePreview::ResolveImageUrl("https://www.ptt.cc/bbs/Gossiping/index.html", true, nullptr);
    check(webPage.url.empty() && webPage.error_reason.empty(), "regular web page stays silent");

    std::printf("PASS: %u image preview URL checks\n", checks);
    return 0;
}
