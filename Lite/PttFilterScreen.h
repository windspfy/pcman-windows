#pragma once
#include "PttFilter.h"
#include "PttWraps.h"
#include <initializer_list>
#include <regex>
#include <string_view>

namespace PttFilter
{
	// Ranges use UTF-16 offsets in decoded rows. The view maps them back to
	// terminal columns, preserving wide glyphs and both halves of Big5 cells.
	struct Span
	{
		size_t begin, end;
		Effect effect;
	};
	using Masks = std::vector<std::vector<Span>>;

	inline void Mark(std::vector<Span>& spans, size_t begin, size_t end, Effect effect)
	{
		if (effect != Effect::None && begin < end) spans.push_back({begin, end, effect});
	}

	inline Effect Strongest(const Settings& settings, Field field, Scope scope, const std::wstring& value)
	{
		Effect effect = Effect::None;
		settings.Match(field, scope, value, [&](size_t, size_t, Effect match, bool) {
			if (match > effect) effect = match;
		});
		return effect;
	}

	inline size_t SkipPadding(const std::wstring& row, size_t start)
	{
		const auto begin = row.find_first_not_of(L' ', start);
		return begin == std::wstring::npos ? row.size() : begin;
	}

	inline size_t EndOfText(const std::wstring& row)
	{
		return row.find_last_not_of(L' ') + 1;
	}

	inline size_t TitleStart(const std::wstring& row, size_t start)
	{
		// A reply/forward prefix precedes the optional board category.
		size_t begin = SkipPadding(row, start);
		if (row.compare(begin, 3, L"Re:") == 0 || row.compare(begin, 3, L"Fw:") == 0)
			begin = SkipPadding(row, begin+3);
		if (begin < row.size() && row[begin] == L'[')
		{
			const auto close = row.find(L']', begin+1);
			if (close != row.npos) begin = SkipPadding(row, close+1);
		}
		return begin;
	}

	inline bool ArticleListHeading(const std::wstring& row)
	{
		std::wstring compact;
		for (auto c : row) if (c != L' ') compact += c;
		return compact.find(L"編號") != compact.npos &&
			compact.find(L"日期作者") != compact.npos && compact.find(L"標題") != compact.npos;
	}

	inline void MaskListRow(const Settings& settings, const std::wstring& row, std::vector<Span>& spans)
	{
		// PTT places flags and push counts between the number and date. The
		// 2-column push count abuts the date ("+爆11/24", " 1211/24").
		// The title mark is "R:" or one wide glyph such as □, 轉 or 鎖.
		static const std::wregex entry(LR"(^([ >●]*(?:[0-9]+|★))[^/]{0,16}[0-9]/[0-9]{1,2} +([A-Za-z0-9]+) +(?:R:|Re:|Fw:|[^\x00-\x7f]) *(.*)$)");
		std::wsmatch m;
		if (!std::regex_match(row, m, entry)) return;
		Effect effect = Strongest(settings, Field::Author, Scope::List, m[2]);
		const size_t title = TitleStart(row, m.position(3)), end = EndOfText(row);
		if (title < end)
			effect = (std::max)(effect, Strongest(settings, Field::Text, Scope::List, row.substr(title, end - title)));
		// Mask the rest of the row but keep the cursor mark and number, so the
		// row is visibly still there.
		Mark(spans, SkipPadding(row, m.length(1)), end, effect);
	}

	// Start of the date / time / floor / IP run that ends row[from, end of text),
	// or the end of text when there is none. A run of bare numbers alone is
	// not metadata ("給 5 分"), but a number may precede or follow a date.
	inline size_t TrailingMeta(const std::wstring& row, size_t from)
	{
		static const std::wregex meta(LR"((?:[0-9]{1,4}/[0-9]{1,2}(?:/[0-9]{1,4})?|[0-9]{1,2}:[0-9]{2}(?::[0-9]{2})?|[0-9]{1,3}(?:\.[0-9]{1,3}){3}|\[?~?#?[0-9]+(?:樓|F)?\]?))");
		const size_t end = EndOfText(row);
		std::vector<std::pair<size_t, bool>> run;  // token start, digits only
		size_t e = end;
		while (e > from)
		{
			const auto space = row.find_last_of(L' ', e - 1);
			const size_t b = space == row.npos || space < from ? from : space + 1;
			if (b == from && b != 0 && row[b - 1] != L' ') break;  // glued to the field before
			const std::wstring token = row.substr(b, e - b);
			if (!std::regex_match(token, meta)) break;
			run.push_back({b, token.find_first_not_of(L"0123456789") == token.npos});
			if (b == from) break;
			e = row.find_last_not_of(L' ', b - 1);
			if (e == row.npos || e < from) break;
			++e;
		}
		for (auto it = run.rbegin(); it != run.rend(); ++it)
			if (!it->second) return it->first;
		return end;
	}

	// Classic rows: "推 ID: text   11/24 10:00".
	inline bool MaskComment(const Settings& settings, const std::wstring& row, std::vector<Span>& spans)
	{
		if (row.size() < 2 || row[1] != L' ' || (row[0] != L'推' && row[0] != L'噓' && row[0] != L'→')) return false;
		static const std::wregex comment(LR"(^(?:推|噓|→) +([A-Za-z0-9]+) *[:：] *(.*)$)");
		std::wsmatch m;
		if (!std::regex_match(row, m, comment)) return true; // Unrecognized comment fields stay visible.
		Effect effect = Strongest(settings, Field::Author, Scope::Comment, m[1]);
		const size_t begin = m.position(2);
		const size_t end = (std::max)(begin, TrailingMeta(row, begin));
		if (begin < end)
			effect = (std::max)(effect, Strongest(settings, Field::Text, Scope::Comment, row.substr(begin, end - begin)));
		Mark(spans, m.position(1), end, effect);  // ID and text; the symbol and time stay visible.
		return true;
	}

	// Fields of one comment row: the commenter ID and the comment text.
	struct CommentFields
	{
		size_t idBegin = 0, idEnd = 0, textBegin = 0, textEnd = 0;
		bool strong = false;  // Recognizable outside the comment area.
	};

	// First row of a comment in the comment-system readers (PTT2 2026/11/28,
	// PTT1 2027/01/09): the ID, then the date, time and floor on the right in
	// gray, which narrow screens shorten or drop. Layouts that keep the text
	// on the same row are accepted as "ID: text".
	inline bool CommentHead(const std::wstring& row, CommentFields& f)
	{
		static const std::wregex head(LR"(^ {0,2}\*?([A-Za-z][A-Za-z0-9]{1,11})(?=$| |[:：]))");
		std::wsmatch m;
		if (!std::regex_search(row, m, head)) return false;
		f.idBegin = m.position(1);
		f.idEnd = f.idBegin + m.length(1);
		const size_t end = EndOfText(row), after = SkipPadding(row, f.idEnd);
		const size_t meta = TrailingMeta(row, after);
		if (after < end && (row[after] == L':' || row[after] == L'：'))
		{
			f.textBegin = SkipPadding(row, after + 1);
			f.textEnd = (std::max)(f.textBegin, meta);
			f.strong = meta < end;
			return true;
		}
		f.textBegin = f.textEnd = f.idEnd;
		f.strong = after < end && after == meta && after - f.idEnd >= 2;
		return after >= end || after == meta;  // Anything else is ordinary text.
	}

	// Plain-text reader rows (the reader's "\" mode), RS not drawn:
	//   [*][-|!]ID|[~]No|MM/DD/YYYY HH:MM|[ip]|text   and   +[*]ID|text
	inline bool RawComment(const std::wstring& row, CommentFields& f, bool& more)
	{
		static const std::wregex raw(LR"(^\x1e?(\+?)\*?[-!]?([A-Za-z][A-Za-z0-9]{1,11})\|)");
		std::wsmatch m;
		if (!std::regex_search(row, m, raw)) return false;
		more = m.length(1) > 0;
		f.idBegin = m.position(2);
		f.idEnd = f.idBegin + m.length(2);
		size_t text = f.idEnd + 1;
		if (!more)
			for (int n = 0; n < 3; ++n)
			{
				const auto bar = row.find(L'|', text);
				if (bar == row.npos) return false;
				text = bar + 1;
			}
		f.textBegin = text;
		f.textEnd = (std::max)(text, EndOfText(row));
		f.strong = true;
		return true;
	}

	inline bool MetadataLabel(const std::wstring& row, std::initializer_list<std::wstring_view> labels)
	{
		if (row.empty() || row.front() != L'※') return false;
		const auto begin = SkipPadding(row, 1);
		for (const auto label : labels)
			if (row.compare(begin, label.size(), label) == 0) return true;
		return false;
	}

	inline bool ArticleMetadata(const std::wstring& row)
	{
		if (!row.empty() && row.front() == L'─') return row.find_first_not_of(L"─ ") == row.npos;
		return MetadataLabel(row, {L"發信站:", L"文章網址:", L"編輯:", L"轉錄者:"});
	}

	// Comments follow these rows at the end of the article text.
	inline bool EndOfArticle(const std::wstring& row)
	{
		return MetadataLabel(row, {L"發信站:", L"文章網址:"});
	}

	inline Masks Analyze(const Settings& settings, const std::vector<std::wstring>& rows,
		const std::vector<Wrap>& wrapped, int first, int last, Article& article)
	{
		Masks masks(rows.size());
		if (rows.size() < 4) { article = {}; return masks; }
		const size_t footer = rows.size() - 1;
		if (!first || rows.back().find(L"瀏覽") == std::wstring::npos)
		{
			for (size_t y = 0; y < 4 && y < footer; ++y)
				if (ArticleListHeading(rows[y]) && (rows.front().find(L"看板") != std::wstring::npos ||
					rows.back().find(L"文章列表") != std::wstring::npos || rows.back().find(L"文章選讀") != std::wstring::npos ||
					rows.back().find(L"系列文章") != std::wstring::npos || rows.back().find(L"文摘列表") != std::wstring::npos))
				{
					article = {};
					article.board = true;
					for (++y; y < footer; ++y) MaskListRow(settings, rows[y], masks[y]);
					return masks;
				}
			// A blank footer is a screen being redrawn; keep the board context.
			if (rows.back().find_first_not_of(L' ') != std::wstring::npos) article = {};
			return masks;
		}
		static const std::wregex byline(LR"(^ *作者 +([A-Za-z0-9]+) +(.*)$)");
		std::wsmatch by;
		const auto board = rows[0].rfind(L" 看板 ");
		const bool header = first == 1 && board != rows[0].npos && SkipPadding(rows[0], board+4) < rows[0].size() &&
			std::regex_match(rows[0], by, byline) &&
			rows[1].find(L"標題") == SkipPadding(rows[1], 0) && rows[2].find(L"時間") == SkipPadding(rows[2], 0);
		if (last < first) { article = {}; return masks; }
		if (header)
		{
			article.author = by[1];
			article.board = true;
			// Line numbers restart with every article, e.g. after "]" or "+".
			const auto heading = rows[0] + rows[1] + rows[2];
			if (article.heading != heading) { article.ForgetComments(); article.heading = heading; }
		}
		// Page one without a board header is mail or another reader. Later
		// pages, including jumps to the end, stay in the article opened from
		// a board list even when its header was never on screen.
		else if (first == 1) article = {};
		if (!article.board) return masks;
		article.first = first;
		article.last = last;
		const auto author = article.author.empty() ? Effect::None :
			Strongest(settings, Field::Author, Scope::Body, article.author);
		size_t y = 0;
		if (header)
		{
			const auto end = rows[0].find_last_not_of(L' ', board - 1) + 1;
			Mark(masks[0], by.position(1), end, author);
			y = 1;
		}
		// The top of a scrolled reader can still contain the title or time.
		if (first <= 2)
		{
			const auto& title = rows[y];
			if (title.find(L"標題") != SkipPadding(title, 0)) { article = {}; return masks; }
			const auto begin = TitleStart(title, title.find(L"標題") + 2);
			const size_t stop = EndOfText(title);
			if (begin < stop)
			{
				Mark(masks[y], begin, stop, author);
				settings.Match(Field::Text, Scope::Body, title.substr(begin, stop - begin),
					[&](size_t pos, size_t length, Effect effect, bool line) {
						if (line) Mark(masks[y], begin, stop, effect);
						else Mark(masks[y], begin + pos, begin + pos + length, effect);
					});
			}
			++y;
		}
		if (first <= 3)
		{
			if (rows[y].find(L"時間") != SkipPadding(rows[y], 0)) { article = {}; return masks; }
			++y;
		}
		// Comment rows on this screen; masks need the whole comment first.
		struct Visible { size_t y; int head; CommentFields fields; };
		std::vector<Visible> visible;
		int head = 0;        // Article line of the current comment's first row.
		size_t headIndent = 0;
		auto add = [&](size_t y, int owner, const CommentFields& f) {
			visible.push_back({y, owner, f});
			article.commentRows[first + int(y)] = {rows[y], owner, rows[y].substr(f.textBegin, f.textEnd - f.textBegin)};
		};
		auto startComment = [&](int line, const std::wstring& id, size_t indent) {
			head = line;
			headIndent = indent;
			article.commenters[line] = id;
		};
		while (y < footer)
		{
			const int line = first + int(y);
			const auto& row = rows[y];
			const bool area = article.comments && line >= article.comments;
			if (MaskComment(settings, row, masks[y])) { head = 0; ++y; continue; }
			if (ArticleMetadata(row))
			{
				if (EndOfArticle(row) && (!article.commentsByMetadata || line + 1 > article.comments))
				{
					article.comments = line + 1;
					article.commentsByMetadata = true;
				}
				head = 0; ++y; continue;
			}
			CommentFields f;
			bool more = false;
			if (RawComment(row, f, more))
			{
				const auto id = row.substr(f.idBegin, f.idEnd - f.idBegin);
				if (!more || !head || !SameText(article.commenters[head], id)) startComment(line, id, f.idBegin);
				add(y, head, f); ++y; continue;
			}
			const size_t indent = SkipPadding(row, 0);
			if (indent == row.size())
			{
				// Blank rows may separate lines of one comment.
				if (!area) head = 0;
				++y; continue;
			}
			const bool isHead = CommentHead(row, f);
			if (isHead && f.strong)
			{
				if (!article.comments || (!article.commentsByMetadata && line < article.comments))
					article.comments = line;
				startComment(line, row.substr(f.idBegin, f.idEnd - f.idBegin), f.idBegin);
				add(y, head, f); ++y; continue;
			}
			CommentFields text;
			text.idBegin = text.idEnd = text.textBegin = indent;
			text.textEnd = EndOfText(row);
			// Indented rows continue the comment above, also when its first
			// row has scrolled off the screen.
			if (head && indent > headIndent) { add(y, head, text); ++y; continue; }
			const auto seen = article.commentRows.find(line);
			if (seen != article.commentRows.end() && seen->second.row == row && article.commenters.count(seen->second.head))
			{
				head = seen->second.head;
				const bool first_row = head == line;
				headIndent = first_row ? f.idBegin : (indent ? indent - 1 : 0);
				add(y, head, first_row && isHead ? f : text); ++y; continue;
			}
			if (area)
			{
				if (isHead)
				{
					startComment(line, row.substr(f.idBegin, f.idEnd - f.idBegin), f.idBegin);
					add(y, head, f); ++y; continue;
				}
				// An unrecognized row in the comment area: a comment by an
				// unknown commenter. Keywords still apply, author rules do not.
				startComment(line, L"", indent ? indent - 1 : 0);
				add(y, head, text); ++y; continue;
			}
			head = 0;
			const size_t start = y;
			std::wstring paragraph;
			std::vector<size_t> offsets;
			do {
				offsets.push_back(paragraph.size());
				const auto next = y+1 < footer && y+1 < wrapped.size() ? wrapped[y+1] : Wrap::Separate;
				size_t end = next == Wrap::Separate ? EndOfText(rows[y]) : rows[y].size();
				if (next == Wrap::BeforeWideGlyph && end && rows[y][end-1] == L' ') --end;
				paragraph.append(rows[y], 0, end);
				Mark(masks[y], 0, EndOfText(rows[y]), author);
				++y;
			} while (y < footer && y < wrapped.size() && wrapped[y] != Wrap::Separate);
			offsets.push_back(paragraph.size());
			const auto leading = SkipPadding(paragraph, 0);
			settings.Match(Field::Text, Scope::Body, paragraph.substr(leading),
				[&](size_t pos, size_t length, Effect effect, bool line) {
					pos += leading;
					// Rows hold paragraph[offsets[n], offsets[n+1]) from column 0.
					for (size_t n = 0; n + 1 < offsets.size(); ++n)
					{
						if (offsets[n] >= pos + length || offsets[n + 1] <= pos) continue;
						if (line) Mark(masks[start+n], 0, EndOfText(rows[start+n]), effect);
						else Mark(masks[start+n], (std::max)(pos, offsets[n]) - offsets[n],
							(std::min)(pos + length, offsets[n + 1]) - offsets[n], effect);
					}
				});
		}
		std::map<int, Effect> effects;
		for (const auto& v : visible)
		{
			if (effects.count(v.head)) continue;
			const auto& id = article.commenters[v.head];
			Effect effect = id.empty() ? Effect::None : Strongest(settings, Field::Author, Scope::Comment, id);
			std::wstring text;
			for (auto it = article.commentRows.lower_bound(v.head); it != article.commentRows.end() && it->second.head == v.head; ++it)
				if (!it->second.text.empty()) { if (!text.empty()) text += L'\n'; text += it->second.text; }
			effects[v.head] = (std::max)(effect, Strongest(settings, Field::Text, Scope::Comment, text));
		}
		for (const auto& v : visible)
		{
			// The ID and the text; the date, time and floor stay visible.
			const auto effect = effects[v.head];
			Mark(masks[v.y], v.fields.idBegin, v.fields.idEnd, effect);
			Mark(masks[v.y], v.fields.textBegin, v.fields.textEnd, effect);
		}
		return masks;
	}
}
