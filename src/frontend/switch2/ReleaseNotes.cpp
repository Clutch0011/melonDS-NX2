/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#include "ReleaseNotes.h"

#include "Theme.h"
#include "UiRender.h"
#include "Updater.h"
#include "Util.h"

#include <algorithm>
#include <ctype.h>
#include <string.h>

namespace Switch2
{

namespace
{

constexpr float kTextSize = 17;
constexpr float kLine = 1.2f; // of the font's own line height
constexpr float kMaxTextW = 880; // longer lines are hard to read
constexpr float kIndent = 22; // per level of a list
constexpr float kMoveStep = 78; // about three lines

std::string Trim(const std::string& s)
{
    const size_t first = s.find_first_not_of(" \t\r");
    return first == std::string::npos ? "" : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

// A line without the marks of a quote before it: a quote is text like any
// other.
std::string Unquoted(const std::string& line)
{
    std::string body = Trim(line);
    while (!body.empty() && body[0] == '>')
        body = Trim(body.substr(1));
    return body;
}

std::vector<std::string> SplitLines(const std::string& text)
{
    std::vector<std::string> lines;
    for (size_t start = 0; start <= text.size();)
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        lines.push_back(std::move(line));
        start = end + 1;
    }
    return lines;
}

// The number of '#' of a heading line, 0 for another.
int HeadingLevel(const std::string& line)
{
    size_t n = 0;
    while (n < line.size() && line[n] == '#')
        n++;
    return n >= 1 && n <= 6 && (n == line.size() || line[n] == ' ') ? (int)n : 0;
}

bool IsWord(char c)
{
    return isalnum((unsigned char)c) || (c & 0x80);
}

using Run = ReleaseNotes::Run;
using Block = ReleaseNotes::Block;

void Append(std::vector<Run>& out, const std::string& text, bool bold)
{
    if (text.empty())
        return;
    if (out.empty() || out.back().Bold != bold)
        out.push_back({"", bold});
    out.back().Text += text;
}

// The bracket that closes the one at i, on the same level.
size_t Closing(const std::string& s, size_t i, char open, char close)
{
    int depth = 0;
    for (size_t k = i; k < s.size(); k++)
    {
        if (s[k] == '\\')
            k++;
        else if (s[k] == open)
            depth++;
        else if (s[k] == close && --depth == 0)
            return k;
    }
    return std::string::npos;
}

// The end of the HTML tag at i: a '>' in quotes is part of it (a picture's
// description: alt="Settings > Input").
size_t TagEnd(const std::string& s, size_t i)
{
    char quote = 0;
    for (size_t k = i + 1; k < s.size(); k++)
    {
        const char c = s[k];
        if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '>')
            return k;
        else if ((c == '"' || c == '\'') && s[k - 1] == '=')
            quote = c;
    }
    return std::string::npos;
}

size_t RunLength(const std::string& s, size_t i)
{
    size_t n = 1;
    while (i + n < s.size() && s[i + n] == s[i])
        n++;
    return n;
}

void ParseInline(const std::string& s, bool bold, std::vector<Run>& out, int depth = 0)
{
    if (depth > 16)
        return Append(out, s, bold);
    for (size_t i = 0; i < s.size();)
    {
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && ispunct((unsigned char)s[i + 1]))
        {
            Append(out, std::string(1, s[i + 1]), bold);
            i += 2;
            continue;
        }
        if (c == '`')
        {
            // Code, as it is.
            const size_t n = RunLength(s, i);
            size_t end = i + n;
            while ((end = s.find('`', end)) != std::string::npos && RunLength(s, end) != n)
                end += RunLength(s, end);
            if (end != std::string::npos)
            {
                Append(out, Trim(s.substr(i + n, end - i - n)), bold);
                i = end + n;
                continue;
            }
            Append(out, s.substr(i, n), bold);
            i += n;
            continue;
        }
        const bool image = c == '!' && i + 1 < s.size() && s[i + 1] == '[';
        if (c == '[' || image)
        {
            const size_t open = i + image;
            const size_t close = Closing(s, open, '[', ']');
            if (close != std::string::npos && close + 1 < s.size() && s[close + 1] == '(')
                if (const size_t end = Closing(s, close + 1, '(', ')'); end != std::string::npos)
                {
                    if (!image)
                        ParseInline(s.substr(open + 1, close - open - 1), bold, out, depth + 1);
                    i = end + 1;
                    continue;
                }
        }
        if (c == '<' && i + 1 < s.size() && (isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/' || s[i + 1] == '!'))
        {
            if (const size_t end = TagEnd(s, i); end != std::string::npos)
            {
                const std::string tag = s.substr(i + 1, end - i - 1);
                if (tag.compare(0, 7, "http://") == 0 || tag.compare(0, 8, "https://") == 0)
                    Append(out, tag, bold);
                else if (strncasecmp(tag.c_str(), "br", 2) == 0)
                    Append(out, " ", bold);
                i = end + 1;
                continue;
            }
        }
        if (c == '*' || c == '_')
        {
            // Emphasis: two are bold; one, for which there is no face, is
            // only taken away. Without its other end it is a character.
            const size_t n = RunLength(s, i);
            const bool opens = i + n < s.size() && s[i + n] != ' ' && !(c == '_' && i > 0 && IsWord(s[i - 1]));
            size_t end = i + n;
            while (opens && (end = s.find(c, end)) != std::string::npos)
            {
                const size_t m = RunLength(s, end);
                if (m == n && s[end - 1] != ' ' && !(c == '_' && end + m < s.size() && IsWord(s[end + m])))
                    break;
                end += m;
            }
            if (opens && end != std::string::npos)
            {
                ParseInline(s.substr(i + n, end - i - n), bold || n >= 2, out, depth + 1);
                i = end + n;
                continue;
            }
            Append(out, s.substr(i, n), bold);
            i += n;
            continue;
        }
        if (c == '&')
        {
            static const struct { const char *Name, *Text; } kEntities[] = {
                {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&nbsp;", " "}};
            bool found = false;
            for (const auto& e : kEntities)
                if (!found && s.compare(i, strlen(e.Name), e.Name) == 0)
                {
                    Append(out, e.Text, bold);
                    i += strlen(e.Name);
                    found = true;
                }
            if (found)
                continue;
        }
        Append(out, std::string(1, c), bold);
        i++;
    }
}

bool HasPicture(const std::string& line)
{
    return line.find("<img") != std::string::npos || line.find("![") != std::string::npos;
}

// The line after a table's names: only bars, dashes, colons and spaces.
bool IsTableRule(const std::string& line)
{
    return line.find('-') != std::string::npos && line.find_first_not_of("|-: \t") == std::string::npos;
}

}

std::vector<Block> ReleaseNotes::ParseMarkdown(const std::string& text)
{
    std::vector<Block> blocks;
    Block block;
    std::string source; // the block's own text so far
    bool open = false;
    auto finish = [&]() {
        if (open)
            ParseInline(Trim(source), false, block.Runs);
        bool empty = true;
        for (const Run& run : block.Runs)
            empty &= run.Text.find_first_not_of(' ') == std::string::npos;
        if (open && !empty) // one that was only a picture leaves nothing
            blocks.push_back(std::move(block));
        block = Block();
        source.clear();
        open = false;
    };
    auto start = [&](Block::Kind what, const std::string& first) {
        finish();
        block.What = what;
        source = first;
        open = true;
    };

    const std::vector<std::string> lines = SplitLines(text);
    bool code = false;
    for (size_t i = 0; i < lines.size(); i++)
    {
        std::string line = lines[i];
        std::string body = Trim(line);
        if (body.compare(0, 3, "```") == 0 || body.compare(0, 3, "~~~") == 0)
        {
            finish();
            code = !code;
            continue;
        }
        if (code)
        {
            finish();
            if (!body.empty())
            {
                block.Runs = {{line, false}};
                blocks.push_back(std::move(block));
                block = Block();
            }
            continue;
        }
        if (!body.empty() && body[0] == '>')
            line = body = Unquoted(body);
        if (body.empty() || body.compare(0, 2, "[!") == 0) // [!NOTE]
        {
            finish();
            continue;
        }
        if (const int level = HeadingLevel(body))
        {
            start(Block::Heading, Trim(body.substr(level)));
            finish();
            continue;
        }
        if (body[0] == '|')
        {
            finish();
            // This line is a row, so the table has an end after it. The rows
            // that follow as this one was told: a table in a quote ("> | a |")
            // has its marks before the bar.
            size_t end = i + 1;
            bool pictures = HasPicture(lines[i]);
            for (; end < lines.size() && Unquoted(lines[end])[0] == '|'; end++)
                pictures |= HasPicture(lines[end]);
            for (; i < end && !pictures; i++)
            {
                const std::string cells = Unquoted(lines[i]) + "|";
                if (IsTableRule(cells))
                    continue;
                std::string row, cell;
                for (size_t k = 1; k < cells.size(); k++)
                {
                    if (cells[k] == '\\' && cells[k + 1] == '|')
                        cell += cells[++k];
                    else if (cells[k] != '|')
                        cell += cells[k];
                    else if (cell = Trim(cell); !cell.empty())
                    {
                        row += (row.empty() ? "" : " \xC2\xB7 ") + cell;
                        cell.clear();
                    }
                }
                start(Block::Paragraph, row);
            }
            finish();
            i = end - 1;
            continue;
        }
        if (body.size() >= 3 && body.find_first_not_of("-*_ ") == std::string::npos && RunLength(body, 0) >= 3)
        {
            finish(); // a rule across the page
            continue;
        }

        const size_t indent = line.find_first_not_of(" \t");
        size_t digits = 0;
        while (digits < body.size() && isdigit((unsigned char)body[digits]))
            digits++;
        const bool dot = body.size() > 1 && strchr("-*+", body[0]) && body[1] == ' ';
        const bool number = digits >= 1 && digits <= 3 && digits + 1 < body.size() &&
                            (body[digits] == '.' || body[digits] == ')') && body[digits + 1] == ' ';
        if (dot || number)
        {
            start(Block::Bullet, body.substr(dot ? 2 : digits + 2));
            block.Level = std::min((int)indent / 2, 4);
            if (number)
                block.Marker = body.substr(0, digits + 1);
        }
        else if (open)
            source += " " + body; // the same text goes on in the next line
        else
            start(Block::Paragraph, body);
    }
    finish();
    return blocks;
}

std::string ReleaseNotes::Changes(const Release& release)
{
    // The section with the version's name. Without one, what comes before
    // the first section.
    std::string before, section;
    bool in = false, any = false;
    for (const std::string& line : SplitLines(release.Notes))
    {
        if (HeadingLevel(line) == 2)
        {
            if (in)
                break;
            any = true;
            std::string name = Trim(line.substr(2));
            if (!name.empty() && (name[0] == 'v' || name[0] == 'V'))
                name.erase(0, 1);
            const size_t n = release.Version.size();
            in = name.compare(0, n, release.Version) == 0 &&
                 (name.size() == n || (name[n] != '.' && !isalnum((unsigned char)name[n])));
            continue;
        }
        if (in)
            section += line + "\n";
        else if (!any)
            before += line + "\n";
    }
    if (in)
        return section;
    return Trim(before).find_first_not_of('\n') == std::string::npos ? release.Notes : before;
}

void ReleaseNotes::Open()
{
    Scroll = ScrollTarget = 0;
    Feed.Refresh();
}

bool ReleaseNotes::Failed()
{
    const ReleaseFeed::View view = Feed.Look();
    return !view.Loading && view.Failed != ReleaseFeed::Problem::None;
}

void ReleaseNotes::Retry()
{
    Feed.Refresh(true);
}

void ReleaseNotes::SetTarget(float y)
{
    ScrollTarget = std::clamp(y, 0.f, Last);
}

void ReleaseNotes::Move(int steps)
{
    SetTarget(ScrollTarget + steps * kMoveStep);
}

void ReleaseNotes::MovePage(int by)
{
    // The last lines of one page are the first of the next.
    SetTarget(ScrollTarget + by * std::max(kMoveStep, PageH - kMoveStep));
}

float ReleaseNotes::AddText(const std::vector<Run>& runs, float x, float y, float width, float size, bool medium,
                            u32 color)
{
    const float lineH = Font.LineHeight(size) * kLine;
    // A line is one piece per weight. A word is what stands between spaces,
    // also when its weight changes within it ("**Auto**,").
    struct Part
    {
        std::string Text;
        FontWeight Weight;
        float W;
    };
    std::vector<Part> word;
    float wordW = 0, lineX = 0;
    bool space = false, lineStarted = false;

    auto put = [&](const std::string& text, FontWeight weight, float w, bool glued) {
        if (glued && !Pieces.empty() && Pieces.back().Weight == weight)
            Pieces.back().Text += text;
        else
            Pieces.push_back({x + lineX, y, text, size, weight, color});
        lineX += w;
    };
    auto newLine = [&]() {
        y += lineH;
        lineX = 0;
        lineStarted = false;
    };
    auto flush = [&]() {
        if (word.empty())
            return;
        const float gap = space && lineStarted ? Font.Measure(" ", size, word[0].Weight) : 0;
        if (lineStarted && lineX + gap + wordW > width)
            newLine();
        else if (gap > 0)
            put(" ", word[0].Weight, gap, true);
        for (const Part& part : word)
        {
            if (lineX + part.W <= width)
            {
                put(part.Text, part.Weight, part.W, lineStarted);
                lineStarted = true;
                continue;
            }
            // Wider than a line: broken where it must be.
            for (size_t i = 0; i < part.Text.size();)
            {
                size_t n = 1;
                while (i + n < part.Text.size() && (part.Text[i + n] & 0xC0) == 0x80)
                    n++;
                const std::string c = part.Text.substr(i, n);
                const float w = Font.Measure(c.c_str(), size, part.Weight);
                if (lineStarted && lineX + w > width)
                    newLine();
                put(c, part.Weight, w, lineStarted);
                lineStarted = true;
                i += n;
            }
        }
        word.clear();
        wordW = 0;
        space = false;
    };

    for (const Run& run : runs)
    {
        const FontWeight weight = medium || run.Bold ? FontWeight::Medium : FontWeight::Regular;
        for (size_t i = 0; i < run.Text.size();)
        {
            if (run.Text[i] == ' ' || run.Text[i] == '\t')
            {
                flush();
                space = true;
                i++;
                continue;
            }
            size_t end = run.Text.find_first_of(" \t", i);
            if (end == std::string::npos)
                end = run.Text.size();
            std::string text = run.Text.substr(i, end - i);
            const float w = Font.Measure(text.c_str(), size, weight);
            word.push_back({std::move(text), weight, w});
            wordW += w;
            i = end;
        }
    }
    flush();
    return y + lineH;
}

void ReleaseNotes::Build(float width)
{
    const Palette& c = Theme::Colors();
    Pieces.clear();
    Shapes.clear();
    BlockY.clear();
    Height = 0;
    if (!Shown.Latest)
        return;

    const Release& release = *Shown.Latest;
    float y = 0;
    BlockY.push_back(y);

    // The version and its day.
    float x = Font.Measure(release.Version.c_str(), 26, FontWeight::Medium) + 14;
    Pieces.push_back({0, y, release.Version, 26, FontWeight::Medium, c.Ink});
    const std::string day = FormatDay(release.Published);
    Pieces.push_back({x, y + 9, day, 16, FontWeight::Regular, c.Dim});
    x += Font.Measure(day.c_str(), 16) + 14;
    if (release.Version == MELONDS_NX2_VERSION)
    {
        const std::string label = T("Installed");
        Shapes.push_back({x, y + 6, Font.Measure(label.c_str(), 14, FontWeight::Medium) + 24, 26, c.Active, 13});
        Pieces.push_back({x + 12, y + 9, label, 14, FontWeight::Medium, c.Ink});
    }
    y += 48;

    const std::vector<Block> blocks = ParseMarkdown(Changes(release));
    for (size_t i = 0; i < blocks.size(); i++)
    {
        const Block& block = blocks[i];
        if (block.What == Block::Heading)
        {
            y += i ? 16 : 0;
            BlockY.push_back(y);
            y = AddText(block.Runs, 0, y, width, 19, true, c.Accent) + 6;
            continue;
        }
        BlockY.push_back(y);
        float left = 0;
        if (block.What == Block::Bullet)
        {
            left = kIndent * (block.Level + 1);
            if (block.Marker.empty())
            {
                const float middle = y + Font.LineHeight(kTextSize) * 0.54f;
                Shapes.push_back({left - 16, middle - 3, 6, 6, block.Level ? c.Faint : c.Dim, 3});
            }
            else
            {
                const float w = Font.Measure(block.Marker.c_str(), kTextSize) + 8;
                left = std::max(left, w + kIndent * block.Level);
                Pieces.push_back({left - w, y, block.Marker, kTextSize, FontWeight::Regular, c.Dim});
            }
        }
        y = AddText(block.Runs, left, y, width - left, kTextSize, false, c.Ink);
        y += block.What == Block::Bullet && i + 1 < blocks.size() && blocks[i + 1].What == Block::Bullet ? 5 : 12;
    }
    Height = y;
}

void ReleaseNotes::Render(UiRender& ui, float titleX, float titleY, const Area& area, const std::string& newer,
                          float noteRight)
{
    const Palette& c = Theme::Colors();
    const ReleaseFeed::View view = Feed.Look();

    // What GitHub said. Its address, when that is a newer version without a
    // file to install.
    std::string note = "github.com/Clutch0011/melonDS-NX2";
    u32 noteColor = c.Dim;
    if (view.Loading)
        note = T("Checking\xE2\x80\xA6");
    else if (view.Failed != ReleaseFeed::Problem::None)
    {
        note = T(view.Failed == ReleaseFeed::Problem::Offline    ? "The Switch is not connected to the internet"
                 : view.Failed == ReleaseFeed::Problem::NoAnswer ? "GitHub could not be reached"
                 : view.Failed == ReleaseFeed::Problem::TooMany  ? "Too many requests to GitHub. Try again later."
                                                                 : "GitHub did not answer as expected");
        noteColor = c.Warn;
    }
    else if (!newer.empty())
    {
        note = TF("Version %s is available", newer.c_str());
        noteColor = c.New;
    }
    else if (view.Latest && Updater::CompareVersions(view.Latest->Version, MELONDS_NX2_VERSION) <= 0)
        note = T("You have the latest version");
    float x = titleX;
    x += Font.Draw(ui, x, titleY, T("Check for updates"), 24, c.Ink, FontWeight::Medium) + 14;
    if (view.Latest || view.Loading)
        Font.Draw(ui, x, titleY + 6, note.c_str(), 16, noteColor, FontWeight::Regular, noteRight - x);
    else
        Font.DrawWrapped(ui, titleX, area.Y + 16, area.W - 24, note.c_str(), 18, noteColor);

    // Laid out again when the notes, the screen's shape or size, or the
    // language are others: the text at the top stays there.
    const float width = std::min(area.W - 24, kMaxTextW);
    const bool other = view.Generation != Shown.Generation;
    if (other || width != ForWidth || ui.Scale() != ForScale || UiLanguage() != ForLanguage)
    {
        size_t block = 0;
        while (block + 1 < BlockY.size() && BlockY[block + 1] <= Scroll + 1)
            block++;
        const float into = BlockY.empty() ? 0 : Scroll - BlockY[block];
        Shown = view;
        ForWidth = width;
        ForScale = ui.Scale();
        ForLanguage = UiLanguage();
        Build(width);
        Last = std::max(0.f, Height - area.H);
        if (!other && block < BlockY.size())
            Scroll = BlockY[block] + (into < 40 ? into : 0);
        Scroll = ScrollTarget = std::clamp(Scroll, 0.f, Last);
    }
    Last = std::max(0.f, Height - area.H);
    PageH = area.H;

    ui.PushClip(area.X - 4, area.Y, area.W + 4, area.H);
    for (const Shape& s : Shapes)
    {
        const float y = area.Y + s.Y - Scroll;
        if (y < area.Y + area.H && y + s.H > area.Y)
            ui.Rect(area.X + s.X, y, s.W, s.H, s.Color, s.Radius);
    }
    for (const Piece& p : Pieces)
    {
        const float y = area.Y + p.Y - Scroll;
        if (y < area.Y + area.H && y + p.Size * 2 > area.Y)
            Font.Draw(ui, area.X + p.X, y, p.Text.c_str(), p.Size, p.Color, p.Weight);
    }
    ui.PopClip();

    if (Last > 0)
    {
        const float barH = std::max(40.f, area.H * area.H / Height);
        const float barY = area.Y + (area.H - barH) * std::clamp(Scroll / Last, 0.f, 1.f);
        ui.Rect(area.X + area.W - 4, area.Y, 4, area.H, c.Line, 2);
        ui.Rect(area.X + area.W - 4, barY, 4, barH, c.Faint, 2);
    }
}

}
