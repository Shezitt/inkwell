// SPDX-License-Identifier: MIT
#include "MarkdownSyntax.h"

#include <QRegularExpression>
#include <QString>

#include <algorithm>
#include <tuple>

using namespace Qt::StringLiterals;

namespace inkwell::markdown {

namespace {

/// Stands in for characters that must not be parsed again, such as code.
constexpr QChar kMasked = u'\x01';

struct Patterns
{
    QRegularExpression fence {u"^ {0,3}(`{3,}|~{3,})(.*)$"_s};
    QRegularExpression heading {u"^ {0,3}(#{1,6})(?:[ \\t]+(.*?))?(?:[ \\t]+#+)?[ \\t]*$"_s};
    QRegularExpression rule {u"^ {0,3}([-*_])(?:[ \\t]*\\1){2,}[ \\t]*$"_s};
    QRegularExpression quote {u"^ {0,3}(?:>[ \\t]?)+"_s};
    QRegularExpression listItem {u"^[ \\t]*([-*+]|\\d{1,9}[.)])[ \\t]+"_s};
    QRegularExpression task {u"^\\[([ xX])\\][ \\t]+"_s};
    QRegularExpression codeSpan {u"(`+)(?!`)(.+?)(?<!`)\\1(?!`)"_s};
    QRegularExpression link {
        u"(\\[)([^\\]\\x01]+)(\\]\\()([^)\\s\\x01]+)(?:[ \\t]+\"[^\"]*\")?(\\))"_s};
    QRegularExpression url {u"(?:https?|ftp)://[^\\s<>\\x01]*[^\\s<>\\x01.,;:!?'\")\\]]"_s};
    QRegularExpression strike {u"(~~)(?=\\S)(.+?)(?<=\\S)(~~)"_s};
    QRegularExpression boldItalic {u"(\\*\\*\\*|___)(?=\\S)(.+?)(?<=\\S)(\\1)"_s};
    QRegularExpression bold {u"(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)(\\1)"_s};
    // A single * or _, not part of ** and, for _, not inside a word (snake_case).
    QRegularExpression italicStar {
        u"(?<![*\\\\])(\\*)(?![*\\s])(.+?)(?<![*\\s\\\\])(\\*)(?!\\*)"_s};
    QRegularExpression italicUnderscore {
        u"(?<![\\w_])(_)(?![_\\s])(.+?)(?<![_\\s])(_)(?![\\w_])"_s};
};

/// The name of a stored image, as isAttachmentName() describes it.
constexpr auto kAttachmentName = u"[0-9a-f]{16}\\.(?:png|jpg|gif|webp)";

struct ImagePatterns
{
    QRegularExpression name {u"^"_s + kAttachmentName + u"$"_s};
    QRegularExpression line {
        u"^[ \\t]*(!\\[([^\\]]*)\\]\\(attachment:("_s + kAttachmentName + u")\\))[ \\t]*$"_s};
    QRegularExpression reference {u"attachment:("_s + kAttachmentName + u")"_s};
    // The width at the end of the alt text: ![|400] or ![a diagram|400].
    QRegularExpression width {u"\\|(\\d{1,5})$"_s};
};

const ImagePatterns &imagePatterns()
{
    static const ImagePatterns instance;
    return instance;
}

const Patterns &patterns()
{
    static const Patterns instance;
    return instance;
}

void add(QList<Span> &spans, qsizetype start, qsizetype length, Style style)
{
    if (length > 0)
        spans.append({start, length, style});
}

void mask(QString &text, qsizetype start, qsizetype length)
{
    for (qsizetype i = start; i < start + length; ++i)
        text[i] = kMasked;
}

/// Emphasis, code, links and URLs within line[from, to). Adds the links to
/// @p links too, if given.
void highlightInline(
    QStringView line, qsizetype from, qsizetype to, QList<Span> &spans, QList<Link> *links)
{
    const Patterns &p = patterns();
    // Work on a copy in which parsed code and URLs are masked, so that
    // emphasis characters inside them are left alone.
    QString text(to, u' ');
    for (qsizetype i = from; i < to; ++i)
        text[i] = line[i];
    for (qsizetype i = 0; i < from; ++i)
        text[i] = kMasked;

    for (auto it = p.codeSpan.globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        add(spans, m.capturedStart(1), m.capturedLength(1), Style::Marker);
        add(spans, m.capturedStart(2), m.capturedLength(2), Style::Code);
        add(spans, m.capturedEnd(2), m.capturedLength(1), Style::Marker);
        add(spans, m.capturedStart(1), m.capturedLength(1), Style::Hideable);
        add(spans, m.capturedEnd(2), m.capturedLength(1), Style::Hideable);
        mask(text, m.capturedStart(), m.capturedLength());
    }
    for (auto it = p.link.globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        add(spans, m.capturedStart(1), 1, Style::Marker);
        add(spans, m.capturedStart(2), m.capturedLength(2), Style::LinkText);
        add(spans, m.capturedStart(3), 2, Style::Marker);
        add(spans, m.capturedStart(4), m.capturedLength(4), Style::Url);
        add(spans, m.capturedStart(5), 1, Style::Marker);
        // Everything but the text, including a title, which has no style of its own.
        add(spans, m.capturedStart(1), 1, Style::Hideable);
        add(spans, m.capturedStart(3), m.capturedEnd() - m.capturedStart(3), Style::Hideable);
        mask(text, m.capturedStart(3), m.capturedEnd() - m.capturedStart(3));
        if (links)
            links->append({m.capturedStart(), m.capturedLength(), m.captured(4)});
    }
    for (auto it = p.url.globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        add(spans, m.capturedStart(), m.capturedLength(), Style::Url);
        mask(text, m.capturedStart(), m.capturedLength());
        if (links)
            links->append({m.capturedStart(), m.capturedLength(), m.captured()});
    }
    const auto emphasis = [&](const QRegularExpression &re, Style style) {
        for (auto it = re.globalMatch(text, from); it.hasNext();) {
            const auto m = it.next();
            add(spans, m.capturedStart(1), m.capturedLength(1), Style::Marker);
            add(spans, m.capturedStart(2), m.capturedLength(2), style);
            add(spans, m.capturedStart(3), m.capturedLength(3), Style::Marker);
            add(spans, m.capturedStart(1), m.capturedLength(1), Style::Hideable);
            add(spans, m.capturedStart(3), m.capturedLength(3), Style::Hideable);
        }
    };
    emphasis(p.strike, Style::Strikethrough);
    // ***text*** is bold and italic; its markers must not be read again as ** or *.
    for (auto it = p.boldItalic.globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        add(spans, m.capturedStart(1), 3, Style::Marker);
        add(spans, m.capturedStart(2), m.capturedLength(2), Style::Bold);
        add(spans, m.capturedStart(2), m.capturedLength(2), Style::Italic);
        add(spans, m.capturedStart(3), 3, Style::Marker);
        add(spans, m.capturedStart(1), 3, Style::Hideable);
        add(spans, m.capturedStart(3), 3, Style::Hideable);
        mask(text, m.capturedStart(1), 3);
        mask(text, m.capturedStart(3), 3);
    }
    emphasis(p.bold, Style::Bold);
    emphasis(p.italicStar, Style::Italic);
    emphasis(p.italicUnderscore, Style::Italic);
}

LineState parseLine(QStringView line, LineState previous, QList<Span> &spans, QList<Link> *links)
{
    const Patterns &p = patterns();
    const QString text = line.toString();
    const qsizetype length = text.size();

    if (previous != LineState::Normal) {
        const QChar fenceChar = previous == LineState::InBacktickFence ? u'`' : u'~';
        const auto m = p.fence.match(text);
        if (m.hasMatch() && m.captured(1).front() == fenceChar
            && m.captured(2).trimmed().isEmpty()) {
            add(spans, 0, length, Style::Marker);
            return LineState::Normal;
        }
        add(spans, 0, length, Style::CodeBlock);
        return previous;
    }

    if (const auto m = p.fence.match(text); m.hasMatch()) {
        const bool backticks = m.captured(1).front() == u'`';
        // A backtick fence's info string cannot contain backticks.
        if (!backticks || !m.captured(2).contains(u'`')) {
            add(spans, 0, length, Style::Marker);
            return backticks ? LineState::InBacktickFence : LineState::InTildeFence;
        }
    }

    if (const auto m = p.heading.match(text); m.hasMatch()) {
        const qsizetype level = m.capturedLength(1);
        const Style style = level == 1 ? Style::Heading1
            : level == 2               ? Style::Heading2
            : level == 3               ? Style::Heading3
                                       : Style::Heading;
        add(spans, 0, length, style);
        add(spans, m.capturedStart(1), level, Style::Marker);
        if (m.capturedLength(2) > 0) {
            if (m.capturedEnd(2) < length)
                add(spans, m.capturedEnd(2), length - m.capturedEnd(2), Style::Marker);
            // The #s with the space after them, and any closing #s. A heading
            // without text keeps its #s, or nothing would be left of it.
            add(spans, m.capturedStart(1), m.capturedStart(2) - m.capturedStart(1),
                Style::Hideable);
            add(spans, m.capturedEnd(2), length - m.capturedEnd(2), Style::Hideable);
            highlightInline(line, m.capturedStart(2), m.capturedEnd(2), spans, links);
        }
        return LineState::Normal;
    }

    if (p.rule.match(text).hasMatch()) {
        add(spans, 0, length, Style::Rule);
        add(spans, 0, length, Style::RuleSymbol);
        return LineState::Normal;
    }

    qsizetype contentStart = 0;
    bool quoted = false;
    if (const auto m = p.quote.match(text); m.hasMatch()) {
        add(spans, 0, m.capturedEnd(), Style::Marker);
        // Bars are drawn beside the text, so the spaces around them go too.
        for (qsizetype i = 0, spaces = 0; i <= m.capturedEnd(); ++i) {
            if (i < m.capturedEnd() && text[i] != u'>')
                continue;
            add(spans, spaces, i - spaces, Style::Hideable);
            if (i < m.capturedEnd())
                add(spans, i, 1, Style::QuoteBarSymbol);
            spaces = i + 1;
        }
        contentStart = m.capturedEnd();
        quoted = true;
    }

    if (const auto m = p.listItem.match(text.sliced(contentStart)); m.hasMatch()) {
        const qsizetype marker = contentStart + m.capturedStart(1);
        const bool bullet = m.capturedLength(1) == 1; // not a number
        add(spans, marker, m.capturedLength(1), Style::ListMarker);
        contentStart += m.capturedEnd();
        if (const auto task = p.task.match(text.sliced(contentStart)); task.hasMatch()) {
            add(spans, contentStart, 3, Style::Marker);
            const bool done = task.captured(1) != u" "_s;
            // The checkbox stands for the bullet, which goes with the space after it.
            if (bullet)
                add(spans, marker, contentStart - marker, Style::Hideable);
            add(spans, contentStart, 3, done ? Style::CheckedBoxSymbol : Style::CheckboxSymbol);
            contentStart += task.capturedEnd();
            if (done)
                add(spans, contentStart, length - contentStart, Style::TaskDone);
        } else if (bullet) {
            add(spans, marker, 1, Style::BulletSymbol);
        }
    }

    if (quoted)
        add(spans, contentStart, length - contentStart, Style::Quote);
    highlightInline(line, contentStart, length, spans, links);
    return LineState::Normal;
}

} // namespace

LineState highlightLine(QStringView line, LineState previous, QList<Span> &spans)
{
    return parseLine(line, previous, spans, nullptr);
}

QList<Link> findLinks(QStringView line, LineState previous)
{
    QList<Span> spans;
    QList<Link> links;
    std::ignore = parseLine(line, previous, spans, &links);
    // Bare URLs are found after links, but may come before them in the line.
    std::sort(
        links.begin(), links.end(), [](const Link &a, const Link &b) { return a.start < b.start; });
    return links;
}

bool isAttachmentName(QStringView name)
{
    return imagePatterns().name.match(name.toString()).hasMatch();
}

std::optional<Image> imageLine(QStringView line, LineState previous)
{
    if (previous != LineState::Normal)
        return std::nullopt;
    const auto m = imagePatterns().line.match(line.toString());
    if (!m.hasMatch())
        return std::nullopt;
    int width = 0;
    if (const auto w = imagePatterns().width.match(m.captured(2)); w.hasMatch())
        width = w.capturedView(1).toInt();
    return Image {m.capturedStart(1), m.capturedLength(1), m.captured(3), width};
}

QString withImageWidth(QStringView line, LineState previous, int width)
{
    QString result = line.toString();
    if (previous != LineState::Normal)
        return result;
    const auto m = imagePatterns().line.match(result);
    if (!m.hasMatch())
        return result;
    QString alt = m.captured(2);
    if (const auto w = imagePatterns().width.match(alt); w.hasMatch())
        alt.truncate(w.capturedStart());
    if (width > 0)
        alt += u"|"_s + QString::number(width);
    return result.replace(m.capturedStart(2), m.capturedLength(2), alt);
}

QStringList attachmentNames(QStringView text)
{
    QStringList names;
    const QString subject = text.toString();
    for (auto it = imagePatterns().reference.globalMatch(subject); it.hasNext();)
        names.append(it.next().captured(1));
    return names;
}

QString imageMarkdown(const QString &name, int width)
{
    const QString alt = width > 0 ? u"|"_s + QString::number(width) : QString();
    return u"![%1](%2%3)"_s.arg(alt, kAttachmentScheme, name);
}

QUrl linkUrl(QStringView target)
{
    const QString trimmed = target.trimmed().toString();
    const QUrl url(
        trimmed.startsWith(u"www."_s, Qt::CaseInsensitive) ? u"https://"_s + trimmed : trimmed);
    if (!url.isValid())
        return {};
    // Only what a browser or a mail client opens. Other schemes, such as
    // file:, could start a program on the user's computer.
    const QString scheme = url.scheme();
    if (scheme == u"mailto"_s)
        return url.path().isEmpty() ? QUrl() : url;
    if (scheme == u"http"_s || scheme == u"https"_s || scheme == u"ftp"_s)
        return url.host().isEmpty() ? QUrl() : url;
    return {};
}

} // namespace inkwell::markdown
