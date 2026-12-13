#pragma once

#include <cstddef>
#include <string>

namespace GoogleSearch
{

inline bool IsAsciiWhitespace(wchar_t ch)
{
	return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\v' || ch == L'\f';
}

// Collapse consecutive whitespace into single spaces and trim leading/trailing whitespace.
inline std::wstring NormalizeQuery(const std::wstring& text)
{
	std::wstring out;
	out.reserve(text.size());
	bool inSpace = true;
	for (size_t i = 0; i < text.size(); ++i)
	{
		const wchar_t ch = text[i];
		if (IsAsciiWhitespace(ch))
		{
			if (!inSpace)
			{
				out.push_back(L' ');
				inSpace = true;
			}
		}
		else
		{
			out.push_back(ch);
			inSpace = false;
		}
	}
	if (!out.empty() && out.back() == L' ')
		out.pop_back();
	return out;
}

inline size_t CharDisplayWidth(wchar_t ch)
{
	return (ch >= 0x20 && ch <= 0x7E) ? 1 : 2;
}

// Format menu item label: 在 Google 上搜尋'...'
// Allows flexible width up to maxDisplayCols (half-width units, default 32 ~ Chrome/ptt-term)
// and truncates with '…' when exceeded; escapes '&' as '&&' for Win32 menus and avoids splitting UTF-16 surrogate pairs.
inline std::wstring FormatMenuLabel(const std::wstring& normalizedQuery, size_t maxDisplayCols = 32)
{
	size_t totalCols = 0;
	for (size_t i = 0; i < normalizedQuery.size(); ++i)
	{
		const wchar_t ch = normalizedQuery[i];
		if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < normalizedQuery.size())
		{
			const wchar_t low = normalizedQuery[i + 1];
			if (low >= 0xDC00 && low <= 0xDFFF)
			{
				totalCols += 2;
				++i;
				continue;
			}
		}
		totalCols += CharDisplayWidth(ch);
	}

	std::wstring snippet;
	if (totalCols > maxDisplayCols)
	{
		const size_t ellipsisCols = 2;
		const size_t budget = maxDisplayCols > ellipsisCols ? (maxDisplayCols - ellipsisCols) : 0;
		size_t used = 0;
		size_t cut = 0;
		while (cut < normalizedQuery.size())
		{
			const wchar_t ch = normalizedQuery[cut];
			size_t step = 1;
			size_t w = CharDisplayWidth(ch);
			if (ch >= 0xD800 && ch <= 0xDBFF && cut + 1 < normalizedQuery.size())
			{
				const wchar_t low = normalizedQuery[cut + 1];
				if (low >= 0xDC00 && low <= 0xDFFF)
				{
					step = 2;
					w = 2;
				}
			}
			if (used + w > budget)
				break;
			used += w;
			cut += step;
		}
		snippet = normalizedQuery.substr(0, cut);
		snippet += L"…";
	}
	else
	{
		snippet = normalizedQuery;
	}

	std::wstring escaped;
	escaped.reserve(snippet.size() + 4);
	for (size_t i = 0; i < snippet.size(); ++i)
	{
		if (snippet[i] == L'&')
			escaped += L"&&";
		else
			escaped.push_back(snippet[i]);
	}

	return L"在 Google 上搜尋'" + escaped + L"'";
}

} // namespace GoogleSearch
