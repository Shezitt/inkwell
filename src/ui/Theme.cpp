// SPDX-License-Identifier: MIT
#include "Theme.h"

#include <QApplication>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

using namespace Qt::StringLiterals;

namespace inkwell::theme {

namespace {

struct Colors
{
    QColor window, windowText, base, alternateBase, text, button, highlight, highlightedText, link,
        linkVisited, toolTipBase, placeholder, disabledText;
};

QPalette makePalette(const Colors &c, bool dark)
{
    // The bevel shades of styles that draw them, darker or lighter than the
    // buttons depending on the background.
    const QColor light = dark ? c.button.lighter(130) : c.button.lighter(105);
    const QColor shadow = dark ? c.button.darker(160) : c.button.darker(140);
    const QColor mid = dark ? c.button.darker(120) : c.button.darker(115);
    QPalette p(c.windowText, c.button, light, shadow, mid, c.text, Qt::white, c.base, c.window);
    p.setColor(QPalette::Midlight, dark ? c.button.lighter(115) : c.button);
    p.setColor(QPalette::Shadow, dark ? Qt::black : c.button.darker(200));
    p.setColor(QPalette::ButtonText, c.windowText);
    p.setColor(QPalette::AlternateBase, c.alternateBase);
    p.setColor(QPalette::Highlight, c.highlight);
    p.setColor(QPalette::HighlightedText, c.highlightedText);
    p.setColor(QPalette::Link, c.link);
    p.setColor(QPalette::LinkVisited, c.linkVisited);
    p.setColor(QPalette::ToolTipBase, c.toolTipBase);
    p.setColor(QPalette::ToolTipText, c.windowText);
    p.setColor(QPalette::PlaceholderText, c.placeholder);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    p.setColor(QPalette::Accent, c.highlight);
#endif
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, c.disabledText);
    p.setColor(QPalette::Disabled, QPalette::Highlight, mid);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, c.disabledText);
    p.setColor(QPalette::Inactive, QPalette::Highlight, c.highlight);
    return p;
}

QString &systemStyle()
{
    static QString name;
    return name;
}

Theme &appliedTheme()
{
    static Theme applied = Theme::System; // what Qt starts with
    return applied;
}

} // namespace

QPalette palette(Theme theme)
{
    switch (theme) {
    case Theme::Light:
        return makePalette({.window = QColor(0xef, 0xef, 0xf1),
                               .windowText = QColor(0x1f, 0x20, 0x23),
                               .base = Qt::white,
                               .alternateBase = QColor(0xf5, 0xf5, 0xf7),
                               .text = QColor(0x1f, 0x20, 0x23),
                               .button = QColor(0xf6, 0xf6, 0xf7),
                               .highlight = QColor(0x38, 0x74, 0xd8),
                               .highlightedText = Qt::white,
                               .link = QColor(0x1f, 0x5f, 0xbf),
                               .linkVisited = QColor(0x7b, 0x3f, 0xb0),
                               .toolTipBase = QColor(0xfd, 0xfd, 0xfd),
                               .placeholder = QColor(0x7c, 0x7f, 0x84),
                               .disabledText = QColor(0xa0, 0xa2, 0xa6)},
            false);
    case Theme::Dark:
        return makePalette({.window = QColor(0x2b, 0x2d, 0x30),
                               .windowText = QColor(0xe6, 0xe6, 0xe6),
                               .base = QColor(0x1e, 0x1f, 0x22),
                               .alternateBase = QColor(0x26, 0x28, 0x2b),
                               .text = QColor(0xe6, 0xe6, 0xe6),
                               .button = QColor(0x31, 0x33, 0x37),
                               .highlight = QColor(0x2f, 0x65, 0xca),
                               .highlightedText = Qt::white,
                               .link = QColor(0x6a, 0xa7, 0xff),
                               .linkVisited = QColor(0xb4, 0x8e, 0xe0),
                               .toolTipBase = QColor(0x31, 0x33, 0x37),
                               .placeholder = QColor(0x8a, 0x8d, 0x91),
                               .disabledText = QColor(0x7f, 0x82, 0x85)},
            true);
    case Theme::System:
        break;
    }
    // Resolves against the system's colours entirely.
    return QPalette();
}

void apply(Theme theme)
{
    // Starting with the system's colours changes nothing, so skip the work.
    if (theme == appliedTheme())
        return;
    appliedTheme() = theme;

    QString &original = systemStyle();
    if (original.isEmpty())
        original = QApplication::style()->name();

    const bool forced = theme != Theme::System;
    const QString wanted = forced ? u"fusion"_s : original;
    if (QApplication::style()->name() != wanted)
        QApplication::setStyle(QStyleFactory::create(wanted));

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Where the system supports it, this also colours the title bar.
    if (theme == Theme::System)
        QGuiApplication::styleHints()->unsetColorScheme();
    else
        QGuiApplication::styleHints()->setColorScheme(
            theme == Theme::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#endif

    QApplication::setPalette(palette(theme));
}

} // namespace inkwell::theme
