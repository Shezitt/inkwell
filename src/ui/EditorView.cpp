// SPDX-License-Identifier: MIT
#include "EditorView.h"

#include "ImageStore.h"
#include "MarkdownHighlighter.h"
#include "core/AutosaveTimer.h"
#include "core/BackgroundWriter.h"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QImageReader>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QSaveFile>
#include <QScrollBar>
#include <QStyle>
#include <QStyleHints>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace inkwell {

namespace {

/// Lines longer than this are hard to read; extra width becomes margin.
constexpr int kMaxTextWidth = 876;
/// Around the text, inside the area the editor paints: on the left, quote
/// bars are drawn there, three levels deep at most.
constexpr int kDocumentMargin = 20;
/// Outside that area, at least.
constexpr int kMinSideMargin = 8;
constexpr qreal kQuoteBarWidth = 2;
constexpr qreal kQuoteBarGap = 8; ///< between a quote bar and the text
constexpr qreal kQuoteBarSpacing = 3; ///< between the bars of nested quotes
constexpr int kTabStopSpaces = 4;

/// Case-folds @p text and strips accents character by character, so that
/// positions in the result are positions in @p text.
QString foldForMatching(QStringView text)
{
    QString folded(text.size(), Qt::Uninitialized);
    for (qsizetype i = 0; i < text.size(); ++i) {
        QChar c = text[i];
        if (c.unicode() >= 0x80 && c.decompositionTag() == QChar::Canonical)
            c = c.decomposition().at(0); // "é" decomposes to "e" plus a combining accent
        folded[i] = c.toCaseFolded();
    }
    return folded;
}

/// The handle at the bottom right corner of a selected image, which resizes it.
QRectF resizeHandle(const QRectF &image)
{
    constexpr qreal kSide = 10;
    return QRectF(image.right() - kSide, image.bottom() - kSide, kSide, kSide);
}

/// Where a press grabs the handle: a little more, as it is small.
QRectF resizeHandleGrip(const QRectF &image)
{
    return resizeHandle(image).adjusted(-4, -4, 4, 4);
}

/// The smallest width an image can be dragged to.
constexpr qreal kMinImageWidth = 16;

/// Where a symbol goes, in the coordinates of the block's origin.
struct SymbolGeometry
{
    QRectF cell; ///< the space the hidden syntax keeps
    QRectF line; ///< the line it is on, across the width of the text
    QRectF lines; ///< all lines of the block, across the width of the text
    qreal baseline = 0;
};

SymbolGeometry symbolGeometry(const QTextBlock &block, const markdown::Span &symbol)
{
    const QTextLayout *layout = block.layout();
    const auto start = int(symbol.start);
    const QTextLine line = layout->lineForTextPosition(start);
    if (!line.isValid())
        return {};
    const QPointF origin = layout->position();
    const qreal left = line.cursorToX(start);
    const qreal right = line.cursorToX(start + int(symbol.length));
    const QTextLine first = layout->lineAt(0);
    const QTextLine last = layout->lineAt(layout->lineCount() - 1);
    return {
        QRectF(left, line.y(), right - left, line.height()).translated(origin),
        QRectF(line.x(), line.y(), line.width(), line.height()).translated(origin),
        QRectF(first.x(), first.y(), first.width(), last.rect().bottom() - first.y())
            .translated(origin),
        origin.y() + line.y() + line.ascent(),
    };
}

} // namespace

EditorView::EditorView(
    PageId id, const QString &body, BackgroundWriter &writer, ImageStore *images, QWidget *parent)
    : QPlainTextEdit(parent)
    , m_pageId(id)
    , m_writer(writer)
    , m_images(images)
    , m_autosave(new AutosaveTimer(this))
    , m_highlighter(new MarkdownHighlighter(static_cast<QObject *>(this)))
    , m_revealTimer(new QTimer(this))
{
    setFrameShape(QFrame::NoFrame);
    // Paint the margins around the text column like the text area itself.
    setBackgroundRole(QPalette::Base);
    setAutoFillBackground(true);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    viewport()->setMouseTracking(true); // to show where a click toggles a task or opens a link
    m_baseFont = font();
    updateTabStops();
    document()->setDocumentMargin(kDocumentMargin);

    setPlainText(body);
    document()->setModified(false);
    m_highlighter->setPalette(palette());
    m_highlighter->setHideSyntax(true);
    m_highlighter->setRevealedBlock(textCursor().block());
    if (m_images) {
        m_highlighter->setImageSizer(
            [this](const markdown::Image &image) { return imageDisplaySize(image); });
        // Any editor may show the image that was read.
        connect(m_images, &ImageStore::loaded, viewport(), qOverload<>(&QWidget::update));
    }
    setMarkdownHighlighting(true);
    m_revealTimer->setSingleShot(true);
    m_revealTimer->setInterval(QGuiApplication::styleHints()->mouseDoubleClickInterval());
    connect(m_revealTimer, &QTimer::timeout, this, [this] {
        if (!m_mouseSelecting)
            revealCursorLine();
    });
    const auto followCursor = [this] {
        if (!m_mouseSelecting)
            revealCursorLine();
    };
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, followCursor);
    // Qt 6.4 moves the cursor without cursorPositionChanged() in selectAll().
    connect(this, &QPlainTextEdit::selectionChanged, this, followCursor);

    connect(document(), &QTextDocument::contentsChanged, m_autosave, &AutosaveTimer::notifyChanged);
    connect(document(), &QTextDocument::modificationChanged, this, &EditorView::saveStateChanged);
    connect(m_autosave, &AutosaveTimer::timeout, this, &EditorView::saveNow);
}

EditorView::~EditorView()
{
    saveNow();
}

bool EditorView::hasUnsavedChanges() const
{
    return document()->isModified() || m_durableTicket < m_queuedTicket;
}

void EditorView::saveNow()
{
    m_autosave->cancel();
    if (!document()->isModified())
        return;
    m_queuedTicket = m_writer.savePage(m_pageId, toPlainText());
    // From now on "modified" means "changed since the last snapshot". Undoing
    // back to exactly this text makes the document unmodified again, which is
    // correct: that text is already saved.
    document()->setModified(false);
}

void EditorView::discardChanges()
{
    m_autosave->cancel();
    document()->setModified(false);
    m_durableTicket = m_queuedTicket;
}

void EditorView::markDurable(quint64 ticket)
{
    if (ticket <= m_durableTicket)
        return;
    m_durableTicket = ticket;
    emit saveStateChanged();
}

TabState EditorView::viewState() const
{
    const int scroll = m_pendingScroll >= 0 ? m_pendingScroll : verticalScrollBar()->value();
    return {m_pageId, textCursor().position(), scroll};
}

void EditorView::restoreViewState(int cursor, int scroll)
{
    QTextCursor textCursor(document());
    textCursor.setPosition(qBound(0, cursor, document()->characterCount() - 1));
    setTextCursor(textCursor);
    m_pendingScroll = std::max(0, scroll);
    if (isVisible())
        applyPendingScroll();
}

bool EditorView::selectFirstMatch(const QStringList &words)
{
    const QString text = foldForMatching(toPlainText());
    qsizetype bestStart = -1;
    qsizetype bestLength = 0;
    bool bestAtWordStart = false;
    for (const QString &word : words) {
        // Search ignores punctuation around words, such as quotes.
        qsizetype first = 0;
        qsizetype last = word.size();
        while (first < last && !word[first].isLetterOrNumber())
            ++first;
        while (last > first && !word[last - 1].isLetterOrNumber())
            --last;
        const QString needle = foldForMatching(QStringView(word).sliced(first, last - first));
        if (needle.isEmpty())
            continue;

        for (qsizetype at = text.indexOf(needle); at >= 0; at = text.indexOf(needle, at + 1)) {
            const bool atWordStart = at == 0 || !text[at - 1].isLetterOrNumber();
            // A word start anywhere beats a match inside a word; then the earliest wins.
            if (bestStart < 0 || (atWordStart && !bestAtWordStart)
                || (atWordStart == bestAtWordStart && at < bestStart)) {
                bestStart = at;
                bestLength = needle.size();
                bestAtWordStart = atWordStart;
            }
            if (atWordStart)
                break; // later ones in the text cannot be better
        }
    }
    if (bestStart < 0)
        return false;

    QTextCursor cursor(document());
    cursor.setPosition(int(bestStart));
    cursor.setPosition(int(bestStart + bestLength), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    // Centre once laid out, which a page that was just opened is not yet.
    QTimer::singleShot(0, this, &QPlainTextEdit::centerCursor);
    return true;
}

void EditorView::setMarkdownHighlighting(bool enabled)
{
    if (enabled != markdownHighlighting())
        m_highlighter->setDocument(enabled ? document() : nullptr);
}

bool EditorView::markdownHighlighting() const
{
    return m_highlighter->document() != nullptr;
}

void EditorView::setHideMarkdownSyntax(bool hide)
{
    m_highlighter->setHideSyntax(hide);
}

bool EditorView::hidesMarkdownSyntax() const
{
    return m_highlighter->hidesSyntax();
}

void EditorView::setZoom(int percent)
{
    if (percent == m_zoom || percent <= 0)
        return;
    m_zoom = percent;
    QFont zoomed = m_baseFont;
    if (m_baseFont.pointSizeF() > 0)
        zoomed.setPointSizeF(m_baseFont.pointSizeF() * percent / 100);
    else
        zoomed.setPixelSize(std::max(1, qRound(m_baseFont.pixelSize() * percent / 100.0)));
    setFont(zoomed);
    updateTabStops();
    updateMargins();
    if (markdownHighlighting())
        m_highlighter->rehighlight(); // heading sizes follow the font
}

void EditorView::changeEvent(QEvent *event)
{
    QPlainTextEdit::changeEvent(event);
    // Follow the system switching between light and dark themes.
    if (event->type() == QEvent::PaletteChange)
        m_highlighter->setPalette(palette());
}

void EditorView::focusOutEvent(QFocusEvent *event)
{
    saveNow();
    QPlainTextEdit::focusOutEvent(event);
}

void EditorView::keyPressEvent(QKeyEvent *event)
{
    if (const auto selected = shownImage(selectedImage())) {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            deleteImage(selected->block);
            return;
        }
        if (event->matches(QKeySequence::Copy)) {
            copyImage(selected->image);
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            selectImage({});
            return;
        }
        // Anything else goes to the text, at the cursor.
        if (event->key() != Qt::Key_Control && event->key() != Qt::Key_Shift
            && event->key() != Qt::Key_Alt && event->key() != Qt::Key_Meta)
            selectImage({});
    }
    QPlainTextEdit::keyPressEvent(event);
    // Whether a key event's modifiers include the key itself depends on the
    // platform.
    if (event->key() == Qt::Key_Control)
        updatePointer(viewport()->mapFromGlobal(QCursor::pos()), true);
}

void EditorView::keyReleaseEvent(QKeyEvent *event)
{
    QPlainTextEdit::keyReleaseEvent(event);
    if (event->key() == Qt::Key_Control)
        updatePointer(viewport()->mapFromGlobal(QCursor::pos()), false);
}

void EditorView::mousePressEvent(QMouseEvent *event)
{
    // Ctrl+click opens a link, without moving the cursor.
    if (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier)
        && openLinkAt(event->position().toPoint()))
        return;
    // A click on a checkbox toggles its task, and leaves the cursor where it
    // is. Without the press, the base class neither selects on a drag nor
    // moves the cursor on the release.
    if (event->button() == Qt::LeftButton && toggleTaskAt(event->position().toPoint()))
        return;
    // A press on the handle of the selected image starts resizing it, and one
    // on an image selects it, leaving the cursor where it is: in its line,
    // the cursor would show its Markdown instead.
    if (event->button() == Qt::LeftButton || event->button() == Qt::RightButton) {
        const QPoint point = event->position().toPoint();
        const auto selected = shownImage(selectedImage());
        if (event->button() == Qt::LeftButton && selected
            && resizeHandleGrip(selected->rect).contains(point)) {
            m_resizeWidth = selected->rect.width();
            return;
        }
        if (const auto hit = imageAt(point)) {
            selectImage(hit->block);
            setFocus(Qt::MouseFocusReason);
            return;
        }
        selectImage({});
    }
    // Revealing the syntax moves the text. While the button is down, that
    // would move it under the pointer, which then selects text. After a
    // click, it would move the word a double-click is meant to select. So
    // the line of a click is revealed once no double-click can follow.
    if (event->button() == Qt::LeftButton)
        m_mouseSelecting = true;
    QPlainTextEdit::mousePressEvent(event);
}

void EditorView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // A link opens once, not also on the second click of a double-click.
    if (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier)
        && linkAt(event->position().toPoint()).isValid())
        return;
    // A double-click on an image goes to its line, to edit its Markdown.
    if (event->button() == Qt::LeftButton) {
        if (const auto hit = imageAt(event->position().toPoint())) {
            selectImage({});
            QTextCursor cursor(hit->block);
            cursor.movePosition(QTextCursor::EndOfBlock);
            setTextCursor(cursor);
            return;
        }
    }
    // The second click of a double-click toggles the task again, as with
    // any checkbox.
    if (event->button() == Qt::LeftButton && toggleTaskAt(event->position().toPoint()))
        return;
    if (event->button() == Qt::LeftButton)
        m_mouseSelecting = true;
    QPlainTextEdit::mouseDoubleClickEvent(event);
}

void EditorView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_resizeWidth) {
        if (const auto selected = shownImage(selectedImage())) {
            const qreal right = event->position().x();
            m_resizeWidth = std::clamp(right - selected->rect.left(), kMinImageWidth,
                std::max(kMinImageWidth, qreal(textWidth())));
            viewport()->update();
        }
        return;
    }
    QPlainTextEdit::mouseMoveEvent(event);
    if (event->buttons() == Qt::NoButton)
        updatePointer(
            event->position().toPoint(), event->modifiers().testFlag(Qt::ControlModifier));
}

void EditorView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_resizeWidth && event->button() == Qt::LeftButton) {
        const qreal width = *std::exchange(m_resizeWidth, std::nullopt);
        if (const QTextBlock block = selectedImage(); block.isValid())
            setImageWidth(block, widthAtNormalZoom(width));
        viewport()->update();
        return;
    }
    QPlainTextEdit::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton && m_mouseSelecting) {
        m_mouseSelecting = false;
        m_revealTimer->start();
    }
}

void EditorView::paintEvent(QPaintEvent *event)
{
    QPlainTextEdit::paintEvent(event);
    paintSymbols(event->rect());
}

void EditorView::resizeEvent(QResizeEvent *event)
{
    // Margins first: the base class wraps the text to the width of the area
    // inside them, and does not wrap again when only the margins change.
    updateMargins();
    QPlainTextEdit::resizeEvent(event);
    if (textWidth() != m_imageTextWidth)
        relayoutImages(); // images may have to shrink, or may grow again
}

void EditorView::showEvent(QShowEvent *event)
{
    QPlainTextEdit::showEvent(event);
    // Wait for the first layout, so the scroll bar has its real range.
    if (m_pendingScroll >= 0)
        QTimer::singleShot(0, this, &EditorView::applyPendingScroll);
}

bool EditorView::viewportEvent(QEvent *event)
{
    // A link's URL is hidden but on the line being edited: say where it goes.
    if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        if (const QUrl url = linkAt(help->pos()); url.isValid()) {
            QToolTip::showText(help->globalPos(),
                tr("%1\nCtrl+click to open").arg(url.toDisplayString()), viewport());
        } else {
            QToolTip::hideText();
            event->ignore();
        }
        return true;
    }
    return QPlainTextEdit::viewportEvent(event);
}

void EditorView::applyPendingScroll()
{
    if (m_pendingScroll < 0)
        return;
    verticalScrollBar()->setValue(m_pendingScroll);
    m_pendingScroll = -1;
}

void EditorView::revealCursorLine()
{
    m_revealTimer->stop();
    m_highlighter->setRevealedBlock(textCursor().block());
}

int EditorView::textWidth() const
{
    // As wide as with a scroll bar, shown or not: if it depended on it,
    // images shrinking to fit as the bar shows could make it go again.
    int width = viewport()->width() - 2 * int(document()->documentMargin());
    if (!verticalScrollBar()->isVisible())
        width -= style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, verticalScrollBar());
    return width;
}

QSize EditorView::imageDisplaySize(const markdown::Image &image) const
{
    const QSize pixels = m_images ? m_images->imageSize(image.name) : QSize();
    if (pixels.isEmpty())
        return {};
    // Pixels as the screen shows them, so a screenshot shows at its real size.
    QSizeF size = image.width > 0
        ? QSizeF(image.width, qreal(image.width) * pixels.height() / pixels.width())
        : QSizeF(pixels) / devicePixelRatioF();
    size *= m_zoom / 100.0;
    if (const int available = textWidth(); available > 0 && size.width() > available)
        size.scale(available, size.height(), Qt::KeepAspectRatio);
    return QSize(std::max(1, qRound(size.width())), std::max(1, qRound(size.height())));
}

void EditorView::relayoutImages()
{
    m_imageTextWidth = textWidth();
    if (!m_images || !markdownHighlighting())
        return;
    for (QTextBlock block = document()->firstBlock(); block.isValid(); block = block.next()) {
        const auto previous = markdown::LineState(std::max(0, block.previous().userState()));
        if (markdown::imageLine(block.text(), previous))
            m_highlighter->rehighlightBlock(block);
    }
}

std::optional<EditorView::ShownImage> EditorView::shownImage(const QTextBlock &block) const
{
    // Only where the highlighter hid the line for it.
    const QList<markdown::Span> symbols
        = m_images ? m_highlighter->symbols(block) : QList<markdown::Span>();
    if (symbols.isEmpty() || symbols.constFirst().style != markdown::Style::ImageSymbol)
        return std::nullopt;
    const auto previous = markdown::LineState(std::max(0, block.previous().userState()));
    const auto image = markdown::imageLine(block.text(), previous);
    const QSize size = image ? imageDisplaySize(*image) : QSize();
    const QTextLayout *layout = block.layout();
    if (!size.isValid() || layout->lineCount() == 0)
        return std::nullopt;
    const QTextLine line = layout->lineAt(0);
    const QPointF topLeft = blockBoundingGeometry(block).translated(contentOffset()).topLeft()
        + layout->position() + QPointF(line.x(), line.y() + MarkdownHighlighter::kImageMargin);
    return ShownImage {block, *image, QRectF(topLeft, size)};
}

std::optional<EditorView::ShownImage> EditorView::imageAt(const QPoint &point) const
{
    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const QRectF rect = blockBoundingGeometry(block).translated(contentOffset());
        if (rect.top() > point.y())
            break;
        if (rect.bottom() < point.y())
            continue;
        if (auto shown = shownImage(block); shown && shown->rect.contains(point))
            return shown;
    }
    return std::nullopt;
}

QTextBlock EditorView::selectedImage() const
{
    if (m_selectedImage.isNull())
        return {};
    const QTextBlock block = m_selectedImage.block();
    return shownImage(block) ? block : QTextBlock();
}

void EditorView::selectImage(const QTextBlock &block)
{
    m_resizeWidth.reset();
    m_selectedImage = block.isValid() ? QTextCursor(block) : QTextCursor();
    viewport()->update();
}

int EditorView::widthAtNormalZoom(qreal shownWidth) const
{
    return std::max(1, qRound(shownWidth * 100 / m_zoom));
}

void EditorView::setImageWidth(const QTextBlock &block, int width)
{
    const auto previous = markdown::LineState(std::max(0, block.previous().userState()));
    const QString line = block.text();
    const QString changed = markdown::withImageWidth(line, previous, width);
    if (changed == line)
        return;
    QTextCursor cursor(block);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    cursor.insertText(changed);
}

void EditorView::deleteImage(const QTextBlock &block)
{
    // The whole line goes, with one of the line breaks around it.
    QTextCursor cursor(block);
    if (block.next().isValid()) {
        cursor.setPosition(block.next().position(), QTextCursor::KeepAnchor);
    } else if (block.previous().isValid()) {
        cursor.setPosition(block.previous().position() + block.previous().length() - 1);
        cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
    } else {
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    }
    selectImage({});
    cursor.removeSelectedText();
}

void EditorView::copyImage(const markdown::Image &image)
{
    const QByteArray bytes = m_images->imageData(image.name);
    if (bytes.isEmpty())
        return;
    auto *mime = new QMimeData;
    // The file's own data, for applications that take it, and the picture.
    const QString suffix = QFileInfo(image.name).suffix();
    mime->setData(u"image/"_s + (suffix == u"jpg"_s ? u"jpeg"_s : suffix), bytes);
    mime->setImageData(QImage::fromData(bytes));
    QGuiApplication::clipboard()->setMimeData(mime);
}

void EditorView::saveImage(const markdown::Image &image)
{
    const QByteArray bytes = m_images->imageData(image.name);
    if (bytes.isEmpty())
        return;
    const QString suffix = QFileInfo(image.name).suffix();
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Image"),
        QDir::home().filePath(tr("image") + u"."_s + suffix), tr("Images (*.%1)").arg(suffix));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        QMessageBox::warning(this, tr("Save Image"),
            tr("Could not save the image to\n%1\n\n%2").arg(path, file.errorString()));
}

void EditorView::contextMenuEvent(QContextMenuEvent *event)
{
    const auto shown = imageAt(event->pos());
    if (!shown) {
        QPlainTextEdit::contextMenuEvent(event);
        return;
    }
    selectImage(shown->block);
    const QTextBlock block = shown->block;
    const markdown::Image image = shown->image;
    QMenu menu(this);
    connect(menu.addAction(tr("&Fit to Width")), &QAction::triggered, this,
        [this, block] { setImageWidth(block, widthAtNormalZoom(textWidth())); });
    QAction *original = menu.addAction(tr("&Original Size"));
    original->setEnabled(image.width > 0);
    connect(original, &QAction::triggered, this, [this, block] { setImageWidth(block, 0); });
    menu.addSeparator();
    connect(menu.addAction(QIcon::fromTheme(u"edit-copy"_s), tr("&Copy Image")),
        &QAction::triggered, this, [this, image] { copyImage(image); });
    connect(menu.addAction(QIcon::fromTheme(u"document-save-as"_s), tr("&Save Image As…")),
        &QAction::triggered, this, [this, image] { saveImage(image); });
    menu.addSeparator();
    connect(menu.addAction(QIcon::fromTheme(u"edit-delete"_s), tr("&Delete Image")),
        &QAction::triggered, this, [this, block] { deleteImage(block); });
    menu.exec(event->globalPos());
}

void EditorView::paintImage(QPainter &painter, const QTextBlock &block)
{
    const auto shown = shownImage(block);
    if (!shown)
        return;
    const bool selected = block == selectedImage();
    QRectF target = shown->rect;
    if (selected && m_resizeWidth) // as it will be once the handle is let go
        target.setSize(QSizeF(*m_resizeWidth, *m_resizeWidth * target.height() / target.width()));
    const qreal ratio = devicePixelRatioF();
    const QPixmap pixmap
        = m_images->pixmap(shown->image.name, (shown->rect.size() * ratio).toSize());
    if (pixmap.isNull()) {
        // Until it is read, or if it cannot be.
        QColor shade = palette().color(QPalette::Text);
        shade.setAlphaF(0.06f);
        painter.setPen(Qt::NoPen);
        painter.setBrush(shade);
        painter.drawRoundedRect(target, 4, 4);
    } else {
        // Read at the size shown, so only scaled while the handle is dragged.
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target, pixmap, QRectF(pixmap.rect()));
    }
    if (!selected)
        return;
    const QColor accent = palette().color(QPalette::Highlight);
    painter.setPen(QPen(accent, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(target.adjusted(1, 1, -1, -1));
    painter.setPen(QPen(palette().color(QPalette::Base), 1));
    painter.setBrush(accent);
    painter.drawRect(resizeHandle(target));
}

bool EditorView::canInsertFromMimeData(const QMimeData *source) const
{
    if (m_images && (source->hasImage() || source->hasUrls()))
        return true;
    return QPlainTextEdit::canInsertFromMimeData(source);
}

void EditorView::insertFromMimeData(const QMimeData *source)
{
    const QStringList names = m_images ? addImages(source) : QStringList();
    if (names.isEmpty()) {
        QPlainTextEdit::insertFromMimeData(source);
        return;
    }
    QStringList lines;
    for (const QString &name : names)
        lines.append(markdown::imageMarkdown(name));

    // Each image on a line of its own, and typing goes on below them.
    QTextCursor cursor = textCursor();
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    if (cursor.positionInBlock() > 0)
        cursor.insertBlock();
    cursor.insertText(lines.join(u'\n'));
    cursor.insertBlock();
    cursor.endEditBlock();
    setTextCursor(cursor);
    ensureCursorVisible();
}

QStringList EditorView::addImages(const QMimeData *source)
{
    QStringList names;
    // Image files, such as those copied in a file manager. Unless all are
    // images, they are pasted as text, as before, and none is stored. Only
    // headers are read to tell, not a whole video, say.
    if (source->hasUrls()) {
        const QList<QUrl> urls = source->urls();
        const bool allImages = std::all_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
            return url.isLocalFile() && !QImageReader::imageFormat(url.toLocalFile()).isEmpty();
        });
        if (!allImages)
            return {};
        for (const QUrl &url : urls) {
            QFile file(url.toLocalFile());
            if (!file.open(QIODevice::ReadOnly))
                continue;
            if (const QString name = m_images->add(file.readAll()); !name.isEmpty())
                names.append(name);
        }
        return names;
    }
    // Text wins: copying text in some applications also offers a picture of it.
    if (source->hasText() && !source->text().isEmpty())
        return {};
    // A file's own data first, so a JPEG stays a JPEG.
    for (const QString &format :
        {u"image/png"_s, u"image/jpeg"_s, u"image/gif"_s, u"image/webp"_s}) {
        if (source->hasFormat(format)) {
            if (const QString name = m_images->add(source->data(format)); !name.isEmpty())
                return {name};
        }
    }
    if (source->hasImage()) {
        if (const QString name = m_images->add(qvariant_cast<QImage>(source->imageData()));
            !name.isEmpty())
            return {name};
    }
    return {};
}

void EditorView::paintSymbols(const QRect &area)
{
    using markdown::Style;
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const QFontMetricsF metrics(font());
    // Symbols take the colours of the syntax they stand for.
    const auto colour
        = [this](Style style) { return m_highlighter->formatFor(style).foreground().color(); };

    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const QRectF rect = blockBoundingGeometry(block).translated(contentOffset());
        if (rect.top() > area.bottom())
            break;
        const QList<markdown::Span> symbols = m_highlighter->symbols(block);
        const auto quoteDepth = std::count_if(symbols.cbegin(), symbols.cend(),
            [](const markdown::Span &symbol) { return symbol.style == Style::QuoteBarSymbol; });
        int quoteBar = 0;
        for (const markdown::Span &symbol : symbols) {
            const SymbolGeometry place = symbolGeometry(block, symbol);
            const QRectF cell = place.cell.translated(rect.topLeft());
            const qreal baseline = place.baseline + rect.top();
            switch (symbol.style) {
            case Style::BulletSymbol: {
                const qreal radius = metrics.xHeight() * 0.33;
                painter.setPen(Qt::NoPen);
                painter.setBrush(colour(Style::ListMarker));
                painter.drawEllipse(
                    QPointF(cell.center().x(), baseline - metrics.xHeight() / 2), radius, radius);
                break;
            }
            case Style::CheckboxSymbol:
            case Style::CheckedBoxSymbol: {
                const qreal side = std::min(cell.width(), metrics.capHeight() * 1.15);
                QRectF box(0, 0, side, side);
                box.moveCenter(QPointF(cell.center().x(), baseline - metrics.capHeight() / 2));
                const qreal radius = side / 5;
                if (symbol.style == Style::CheckboxSymbol) {
                    const qreal width = std::max(1.0, side / 10);
                    painter.setPen(QPen(colour(Style::ListMarker), width));
                    painter.setBrush(Qt::NoBrush);
                    const qreal inset = width / 2;
                    painter.drawRoundedRect(
                        box.adjusted(inset, inset, -inset, -inset), radius, radius);
                    break;
                }
                painter.setPen(Qt::NoPen);
                painter.setBrush(colour(Style::ListMarker));
                painter.drawRoundedRect(box, radius, radius);
                painter.setPen(QPen(palette().color(QPalette::Base), side / 7, Qt::SolidLine,
                    Qt::RoundCap, Qt::RoundJoin));
                const QPointF tick[] {
                    box.topLeft() + QPointF(0.26, 0.52) * side,
                    box.topLeft() + QPointF(0.43, 0.69) * side,
                    box.topLeft() + QPointF(0.75, 0.33) * side,
                };
                painter.drawPolyline(tick, 3);
                break;
            }
            case Style::QuoteBarSymbol: {
                // Beside the text, in the margin, as wrapped lines start
                // where the > is. From the top of the block to its bottom,
                // so the bars of a quote's lines join; the outermost quote's
                // bar is the leftmost.
                const QRectF lines = place.lines.translated(rect.topLeft());
                const qreal right = lines.left() - kQuoteBarGap
                    - qreal(quoteDepth - 1 - quoteBar++) * (kQuoteBarWidth + kQuoteBarSpacing);
                painter.fillRect(
                    QRectF(right - kQuoteBarWidth, lines.top(), kQuoteBarWidth, lines.height()),
                    colour(Style::Marker));
                break;
            }
            case Style::ImageSymbol:
                paintImage(painter, block);
                break;
            case Style::RuleSymbol: {
                const QRectF line = place.line.translated(rect.topLeft());
                const qreal thickness = std::max(1.0, std::round(metrics.height() / 16));
                const qreal top = std::round(line.center().y() - thickness / 2);
                painter.fillRect(
                    QRectF(line.left(), top, line.width(), thickness), colour(Style::Rule));
                break;
            }
            default:
                break;
            }
        }
    }
}

QTextCursor EditorView::taskMarkAt(const QPoint &point) const
{
    const QTextBlock block = cursorForPosition(point).block();
    const QPointF origin = blockBoundingGeometry(block).translated(contentOffset()).topLeft();
    for (const markdown::Span &symbol : m_highlighter->symbols(block)) {
        if (symbol.style != markdown::Style::CheckboxSymbol
            && symbol.style != markdown::Style::CheckedBoxSymbol)
            continue;
        if (symbolGeometry(block, symbol).cell.translated(origin).contains(point)) {
            // Between the brackets: a space, or an x when done.
            QTextCursor mark(block);
            mark.setPosition(block.position() + int(symbol.start) + 1);
            mark.setPosition(mark.position() + 1, QTextCursor::KeepAnchor);
            return mark;
        }
    }
    return {};
}

bool EditorView::toggleTaskAt(const QPoint &point)
{
    QTextCursor mark = taskMarkAt(point);
    if (mark.isNull())
        return false;
    // An edit like any other: it can be undone, and is saved.
    mark.insertText(mark.selectedText() == u" "_s ? u"x"_s : u" "_s);
    return true;
}

QUrl EditorView::linkAt(const QPoint &point) const
{
    // Links are found where they are styled, from the state the highlighter
    // keeps with each block: none in a code block, for instance.
    if (!markdownHighlighting())
        return {};
    const QTextBlock block = cursorForPosition(point).block();
    const QTextLayout *layout = block.layout();
    const QPointF inLayout = QPointF(point)
        - blockBoundingGeometry(block).translated(contentOffset()).topLeft() - layout->position();
    for (int i = 0; i < layout->lineCount(); ++i) {
        const QTextLine line = layout->lineAt(i);
        if (!line.naturalTextRect().contains(inLayout))
            continue;
        // The character under the point. Hidden ones have no width, so the
        // part of a link that shows is the part that can be clicked.
        const int position = line.xToCursor(inLayout.x(), QTextLine::CursorOnCharacter);
        const int state = block.previous().userState();
        const auto previous = state < 0 ? markdown::LineState::Normal : markdown::LineState(state);
        for (const markdown::Link &link : markdown::findLinks(block.text(), previous)) {
            if (position >= link.start && position < link.start + link.length)
                return markdown::linkUrl(link.target);
        }
        break;
    }
    return {};
}

bool EditorView::openLinkAt(const QPoint &point)
{
    const QUrl url = linkAt(point);
    if (!url.isValid())
        return false;
    QDesktopServices::openUrl(url);
    return true;
}

void EditorView::updatePointer(const QPoint &point, bool controlHeld)
{
    if (const auto selected = shownImage(selectedImage());
        selected && resizeHandleGrip(selected->rect).contains(point)) {
        if (viewport()->cursor().shape() != Qt::SizeFDiagCursor)
            viewport()->setCursor(Qt::SizeFDiagCursor);
        return;
    }
    if (imageAt(point)) {
        if (viewport()->cursor().shape() != Qt::ArrowCursor)
            viewport()->setCursor(Qt::ArrowCursor);
        return;
    }
    const bool clickable = !taskMarkAt(point).isNull() || (controlHeld && linkAt(point).isValid());
    const Qt::CursorShape shape = clickable ? Qt::PointingHandCursor : Qt::IBeamCursor;
    if (viewport()->cursor().shape() != shape)
        viewport()->setCursor(shape);
}

void EditorView::updateMargins()
{
    const int maxTextWidth = kMaxTextWidth * m_zoom / 100;
    const int side = std::max(kMinSideMargin, (width() - maxTextWidth) / 2);
    if (viewportMargins().left() != side)
        setViewportMargins(side, 0, side, 0);
}

void EditorView::updateTabStops()
{
    setTabStopDistance(QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * kTabStopSpaces);
}

void EditorView::wheelEvent(QWheelEvent *event)
{
    if (!(event->modifiers() & Qt::ControlModifier)) {
        QPlainTextEdit::wheelEvent(event);
        return;
    }
    // A mouse wheel moves 120 per notch; touchpads send many small deltas.
    m_wheelDelta += event->angleDelta().y();
    const int steps = m_wheelDelta / QWheelEvent::DefaultDeltasPerStep;
    m_wheelDelta %= QWheelEvent::DefaultDeltasPerStep;
    if (steps != 0)
        emit zoomRequested(steps);
    event->accept();
}

} // namespace inkwell
