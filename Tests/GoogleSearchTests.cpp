#include "../Lite/GoogleSearch.h"

#include <cstdio>
#include <string>

namespace
{

int Check(bool condition, const char* name)
{
	if (!condition)
	{
		std::printf("FAIL GoogleSearchTests: %s\n", name);
		return 1;
	}
	return 0;
}

} // namespace

int RunGoogleSearchTests()
{
	int failures = 0;

	// NormalizeQuery
	failures += Check(GoogleSearch::NormalizeQuery(L"").empty(), "empty_query");
	failures += Check(GoogleSearch::NormalizeQuery(L"   \t\r\n  ").empty(), "whitespace_only_query");
	failures += Check(GoogleSearch::NormalizeQuery(L"  hello \r\n\t world  ") == L"hello world", "collapse_whitespace");

	// FormatMenuLabel
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"ptt") == L"在 Google 上搜尋'ptt'",
		"label_basic");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"A & B") == L"在 Google 上搜尋'A && B'",
		"label_escape_ampersand");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"12345678", 8) == L"在 Google 上搜尋'12345678'",
		"label_exact_ascii_fit");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"123456789", 8) == L"在 Google 上搜尋'123456…'",
		"label_truncate_ascii");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"台灣美食地圖", 8) ==
			L"在 Google 上搜尋'台灣美…'",
		"label_truncate_cjk");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"12345678901234567890123456789012") ==
			L"在 Google 上搜尋'12345678901234567890123456789012'",
		"label_default_flexible_fit");
	failures += Check(
		GoogleSearch::FormatMenuLabel(L"123456789012345678901234567890123") ==
			L"在 Google 上搜尋'123456789012345678901234567890…'",
		"label_default_flexible_truncate");

	// Surrogate pair at truncation boundary: 5 'a' + U+1F600 (width 2) + "bc" (total 9 > 8) -> budget 6 keeps 5 'a'
	std::wstring surrogateBoundary(5, L'a');
	surrogateBoundary += L"😀bc";
	failures += Check(
		GoogleSearch::FormatMenuLabel(surrogateBoundary, 8) ==
			L"在 Google 上搜尋'" + std::wstring(5, L'a') + L"…'",
		"label_surrogate_boundary");

	std::printf("GoogleSearchTests: %s\n", failures == 0 ? "PASS" : "FAIL");
	return failures;
}
