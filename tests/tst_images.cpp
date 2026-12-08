// SPDX-License-Identifier: MIT
#include "TestNotebook.h"
#include "core/MarkdownSyntax.h"
#include "ui/EditorView.h"
#include "ui/ImageStore.h"
#include "ui/MarkdownHighlighter.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QUrl>

#include <memory>

using namespace Qt::StringLiterals;
using namespace inkwell;

namespace {

constexpr int kMargin = MarkdownHighlighter::kImageMargin;

QImage filled(int width, int height, Qt::GlobalColor colour)
{
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(colour);
    return image;
}

QByteArray encoded(const QImage &image, const char *format)
{
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, format);
    return data;
}

/// Puts @p mime on the clipboard and pastes it into @p editor, as Ctrl+V does.
void paste(EditorView &editor, QMimeData *mime)
{
    QApplication::clipboard()->setMimeData(mime);
    editor.paste();
}

/// The names of the images in @p text, in order.
QStringList imageNames(const QString &text)
{
    return markdown::attachmentNames(text);
}

/// Sends a mouse event to @p editor's viewport, with exact buttons and no
/// modifiers, which QTest's helpers do not all keep.
void mouse(EditorView &editor, QEvent::Type type, const QPointF &point, Qt::MouseButton button,
    Qt::MouseButtons buttons)
{
    QWidget *viewport = editor.viewport();
    QMouseEvent event(type, point, viewport->mapToGlobal(point), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(viewport, &event);
}

void click(EditorView &editor, const QPointF &point)
{
    mouse(editor, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
    mouse(editor, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
}

/// Drags from @p from to @p to with the left button.
void drag(EditorView &editor, const QPointF &from, const QPointF &to)
{
    mouse(editor, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(editor, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    mouse(editor, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    mouse(editor, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

/// Triggers the action named @p text of the context menu at @p point.
void chooseFromContextMenu(EditorView &editor, const QPointF &point, const QString &text)
{
    QTimer::singleShot(0, &editor, [text] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        QVERIFY(menu);
        for (QAction *action : menu->actions()) {
            if (action->text() == text) {
                menu->close();
                action->trigger();
                return;
            }
        }
        menu->close();
        QFAIL("no such action");
    });
    QContextMenuEvent event(
        QContextMenuEvent::Mouse, point.toPoint(), editor.viewport()->mapToGlobal(point.toPoint()));
    QApplication::sendEvent(editor.viewport(), &event);
}

/// How tall line @p number of @p editor is laid out.
qreal lineHeight(EditorView &editor, int number)
{
    // Asking the layout for the block lays it out first, if it changed. Its
    // height would include the document's margin for the last block.
    const QTextBlock block = editor.document()->findBlockByNumber(number);
    std::ignore = editor.document()->documentLayout()->blockBoundingRect(block);
    return block.layout()->lineAt(0).height();
}

} // namespace

/// Where the image of line @p number of @p editor is drawn.
QRectF imageRect(EditorView &editor, int number)
{
    const QTextBlock block = editor.document()->findBlockByNumber(number);
    std::ignore = lineHeight(editor, number);
    const auto image = markdown::imageLine(block.text(), markdown::LineState::Normal)
                           .value_or(markdown::Image());
    return QRectF(editor.cursorRect(QTextCursor(block)).topLeft() + QPointF(0, kMargin),
        editor.imageDisplaySize(image));
}

class TestImages : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<TestNotebook> m_notebook;
    std::unique_ptr<ImageStore> m_images;

    /// An editor of a new page with @p body, shown 700 pixels wide.
    std::unique_ptr<EditorView> editor(const QString &body)
    {
        auto view = std::make_unique<EditorView>(
            m_notebook->newPage(body), body, *m_notebook->writer, m_images.get());
        view->resize(700, 500);
        view->show();
        if (!QTest::qWaitForWindowExposed(view.get()))
            return {};
        return view;
    }

    /// Stores @p image as if pasted in an earlier session.
    QString stored(const QImage &image)
    {
        const QString name = u"%1.png"_s.arg(qulonglong(image.pixel(0, 0)), 16, 16, QChar(u'0'));
        if (!m_notebook->store->addAttachment(
                {name, u"image/png"_s, image.width(), image.height()}, encoded(image, "PNG")))
            return {};
        m_images = std::make_unique<ImageStore>(*m_notebook->store, *m_notebook->writer);
        return name;
    }

private slots:
    void init()
    {
        m_notebook = std::make_unique<TestNotebook>();
        QVERIFY(m_notebook->open());
        m_images = std::make_unique<ImageStore>(*m_notebook->store, *m_notebook->writer);
    }

    void cleanup()
    {
        QApplication::clipboard()->clear();
        m_images.reset();
        m_notebook.reset();
    }

    void pastesImageDataOnALineOfItsOwn()
    {
        auto view = editor(u"before after"_s);
        QTextCursor cursor = view->textCursor();
        cursor.setPosition(7);
        view->setTextCursor(cursor);

        const QByteArray png = encoded(filled(40, 30, Qt::red), "PNG");
        auto *mime = new QMimeData;
        mime->setData(u"image/png"_s, png);
        paste(*view, mime);

        const QString text = view->toPlainText();
        const QStringList names = imageNames(text);
        QCOMPARE(names.size(), 1);
        QVERIFY(QRegularExpression(u"^[0-9a-f]{16}\\.png$"_s).match(names.first()).hasMatch());
        QCOMPARE(text, u"before \n![](attachment:%1)\nafter"_s.arg(names.first()));
        // Typing goes on below the image.
        QCOMPARE(view->textCursor().block().text(), u"after"_s);
        QCOMPARE(view->textCursor().positionInBlock(), 0);

        // Stored as it was, PNG data and all, once the writer gets to it.
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(m_notebook->store->attachments(),
            (QList<Attachment> {{names.first(), u"image/png"_s, 40, 30}}));
        QCOMPARE(m_notebook->store->attachmentData(names.first()), png);
    }

    void encodesAnImageWithoutFileData()
    {
        auto view = editor(QString());
        auto *mime = new QMimeData;
        mime->setImageData(filled(20, 10, Qt::blue));
        paste(*view, mime);

        const QStringList names = imageNames(view->toPlainText());
        QCOMPARE(names.size(), 1);
        QVERIFY(names.first().endsWith(u".png"_s));
        QCOMPARE(view->toPlainText(), u"![](attachment:%1)\n"_s.arg(names.first()));
        QVERIFY(m_notebook->writer->flush(5000));
        const QImage back = QImage::fromData(*m_notebook->store->attachmentData(names.first()));
        QCOMPARE(back.size(), QSize(20, 10));
        QCOMPARE(back.pixelColor(5, 5), QColor(Qt::blue));
    }

    void pastesImageFiles()
    {
        QTemporaryDir dir;
        const QString jpegPath = dir.filePath(u"photo.jpg"_s);
        const QByteArray jpeg = encoded(filled(16, 8, Qt::green), "JPEG");
        {
            QFile file(jpegPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(jpeg);
        }
        auto view = editor(QString());
        auto *mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(jpegPath), QUrl::fromLocalFile(jpegPath)});
        paste(*view, mime);

        const QStringList names = imageNames(view->toPlainText());
        QCOMPARE(names.size(), 2);
        QVERIFY(names.at(0) != names.at(1));
        QCOMPARE(view->toPlainText(),
            u"![](attachment:%1)\n![](attachment:%2)\n"_s.arg(names.at(0), names.at(1)));
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(m_notebook->store->attachmentData(names.at(0)), jpeg); // a JPEG stays one
        QCOMPARE(m_notebook->store->attachments().constFirst().mimeType, u"image/jpeg"_s);
    }

    void convertsOtherImageFormatsToPng()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"old.bmp"_s);
        QVERIFY(filled(6, 4, Qt::yellow).save(path, "BMP"));
        auto view = editor(QString());
        auto *mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(path)});
        paste(*view, mime);

        const QStringList names = imageNames(view->toPlainText());
        QCOMPARE(names.size(), 1);
        QVERIFY(names.first().endsWith(u".png"_s));
        QVERIFY(m_notebook->writer->flush(5000));
        const QByteArray data = *m_notebook->store->attachmentData(names.first());
        QVERIFY(data.startsWith("\x89PNG"));
        QCOMPARE(QImage::fromData(data).size(), QSize(6, 4));
    }

    void pastesOtherFilesAsBefore_data()
    {
        QTest::addColumn<bool>("withImage");
        QTest::newRow("alone") << false;
        QTest::newRow("with an image") << true;
    }

    void pastesOtherFilesAsBefore()
    {
        QFETCH(bool, withImage);
        QTemporaryDir dir;
        const QString path = dir.filePath(u"notes.txt"_s);
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("not an image");
        }
        const QString imagePath = dir.filePath(u"a.png"_s);
        QVERIFY(filled(4, 4, Qt::red).save(imagePath));
        auto view = editor(QString());
        auto *mime = new QMimeData;
        QList<QUrl> urls {QUrl::fromLocalFile(path)};
        if (withImage)
            urls.prepend(QUrl::fromLocalFile(imagePath));
        mime->setUrls(urls);
        mime->setText(path);
        paste(*view, mime);
        QCOMPARE(view->toPlainText(), path);
        QVERIFY(m_notebook->writer->flush(5000));
        QVERIFY(m_notebook->store->attachments().isEmpty()); // none stored
    }

    void prefersTextOverAPictureOfIt()
    {
        auto view = editor(QString());
        auto *mime = new QMimeData;
        mime->setText(u"some text"_s);
        mime->setImageData(filled(20, 10, Qt::blue));
        paste(*view, mime);
        QCOMPARE(view->toPlainText(), u"some text"_s);
        QVERIFY(m_notebook->writer->flush(5000));
        QVERIFY(m_notebook->store->attachments().isEmpty());
    }

    void undoRemovesThePastedImageAtOnce()
    {
        auto view = editor(u"ab"_s);
        QTextCursor cursor = view->textCursor();
        cursor.setPosition(1);
        view->setTextCursor(cursor);
        auto *mime = new QMimeData;
        mime->setImageData(filled(20, 10, Qt::blue));
        paste(*view, mime);
        QCOMPARE(imageNames(view->toPlainText()).size(), 1);
        view->undo();
        QCOMPARE(view->toPlainText(), u"ab"_s);
    }

    void showsTheImageInPlaceOfItsLine()
    {
        const QString name = stored(filled(40, 30, Qt::red));
        auto view = editor(u"text\n![](attachment:%1)\nmore"_s.arg(name));
        QSignalSpy loaded(m_images.get(), &ImageStore::loaded);

        // The line is as tall as the image, and the image is drawn there once read.
        QCOMPARE(lineHeight(*view, 1), 30.0 / view->devicePixelRatioF() + 2 * kMargin);
        QTRY_VERIFY(!loaded.isEmpty());
        const QTextBlock block = view->document()->findBlockByNumber(1);
        const QPointF topLeft
            = view->cursorRect(QTextCursor(block)).topLeft() + QPointF(0, kMargin);
        QTRY_COMPARE(view->viewport()->grab().toImage().pixelColor(
                         (topLeft + QPointF(20, 15)).toPoint() * view->devicePixelRatioF()),
            QColor(Qt::red));

        // On the line being edited, its Markdown shows instead.
        QTextCursor cursor(block);
        view->setTextCursor(cursor);
        QCOMPARE(lineHeight(*view, 1), lineHeight(*view, 0));
    }

    void sizesImagesByTheirWidthZoomAndTheText()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        auto view = editor(u"text\n![|100](attachment:%1)\n![](attachment:%1)"_s.arg(name));
        QCOMPARE(view->imageDisplaySize({0, 0, name, 100}), QSize(100, 50));
        QCOMPARE(lineHeight(*view, 1), 50.0 + 2 * kMargin);

        view->setZoom(200);
        QCOMPARE(view->imageDisplaySize({0, 0, name, 100}), QSize(200, 100));
        QCOMPARE(lineHeight(*view, 1), 100.0 + 2 * kMargin);
        view->setZoom(100);

        // Never wider than the text: narrowing the editor shrinks the image.
        view->resize(300, 500);
        QTRY_VERIFY(lineHeight(*view, 2) < 200.0 + 2 * kMargin);
        const QSize shrunk = view->imageDisplaySize({0, 0, name, 0});
        QVERIFY(shrunk.width() <= view->viewport()->width());
        QCOMPARE(lineHeight(*view, 2), qreal(shrunk.height() + 2 * kMargin));
        view->resize(1000, 500);
        QTRY_COMPARE(lineHeight(*view, 2), 200.0 / view->devicePixelRatioF() + 2 * kMargin);

        // The scroll bar showing up leaves images be, even those as wide as the text.
        view->resize(400, 300);
        const QSize before = view->imageDisplaySize({0, 0, name, 0});
        QVERIFY(!view->verticalScrollBar()->isVisible());
        QVERIFY(before.width() < 400);
        QTextCursor end(view->document());
        end.movePosition(QTextCursor::End);
        end.insertText(u"\nline"_s.repeated(80));
        QTRY_VERIFY(view->verticalScrollBar()->isVisible());
        QCOMPARE(view->imageDisplaySize({0, 0, name, 0}), before);
    }

    void showsTheTextOfImagesItCannotShow()
    {
        const QString name = stored(filled(40, 30, Qt::red));
        auto view = editor(u"text\n![](attachment:0123456789abcdef.png)"_s);
        QCOMPARE(lineHeight(*view, 1), lineHeight(*view, 0)); // not stored
        auto shown = editor(u"text\n![](attachment:%1)"_s.arg(name));
        QVERIFY(lineHeight(*shown, 1) > lineHeight(*shown, 0));
        shown->setHideMarkdownSyntax(false); // the syntax shows, so does the line
        QCOMPARE(lineHeight(*shown, 1), lineHeight(*shown, 0));
    }

    void selectsAnImageWithAClick()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        const QString body = u"text\n![](attachment:%1)\nmore"_s.arg(name);
        auto view = editor(body);
        const QRectF image = imageRect(*view, 1);
        QVERIFY(!view->selectedImage().isValid());

        click(*view, image.center());
        QCOMPARE(view->selectedImage().blockNumber(), 1);
        // The cursor stays, so the image does not turn into its Markdown.
        QCOMPARE(view->textCursor().position(), 0);
        QTest::qWait(QApplication::styleHints()->mouseDoubleClickInterval() + 50);
        QCOMPARE(lineHeight(*view, 1), image.height() + 2 * kMargin);

        // Escape, or a click elsewhere, lets go of it.
        QTest::keyClick(view->viewport(), Qt::Key_Escape);
        QVERIFY(!view->selectedImage().isValid());
        click(*view, image.center());
        click(*view, imageRect(*view, 1).bottomRight() + QPointF(-1, 30));
        QVERIFY(!view->selectedImage().isValid());

        // Typing goes to the cursor, and lets go of the image.
        view->setTextCursor(QTextCursor(view->document()));
        click(*view, image.center());
        QTest::keyClicks(view->viewport(), u"x"_s);
        QVERIFY(!view->selectedImage().isValid());
        QCOMPARE(view->toPlainText(), u"x"_s + body);
    }

    void deletesTheSelectedImage()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        const QString body = u"text\n![](attachment:%1)\nmore"_s.arg(name);
        auto view = editor(body);
        click(*view, imageRect(*view, 1).center());
        QTest::keyClick(view->viewport(), Qt::Key_Delete);
        QCOMPARE(view->toPlainText(), u"text\nmore"_s);
        QVERIFY(!view->selectedImage().isValid());
        view->undo();
        QCOMPARE(view->toPlainText(), body);

        // The last line goes with the line break before it.
        auto last = editor(u"text\n![](attachment:%1)"_s.arg(name));
        click(*last, imageRect(*last, 1).center());
        QTest::keyClick(last->viewport(), Qt::Key_Backspace);
        QCOMPARE(last->toPlainText(), u"text"_s);
    }

    void resizesAnImageByDraggingItsHandle()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        auto view = editor(u"text\n![](attachment:%1)"_s.arg(name));
        const QRectF image = imageRect(*view, 1);
        const QPointF handle = image.bottomRight() - QPointF(4, 4);

        // Nothing to drag until the image is selected.
        drag(*view, handle, handle - QPointF(200, 0));
        QCOMPARE(view->toPlainText(), u"text\n![](attachment:%1)"_s.arg(name));

        // The text changes once, when the handle is let go.
        mouse(*view, QEvent::MouseButtonPress, handle, Qt::LeftButton, Qt::LeftButton);
        mouse(*view, QEvent::MouseMove, QPointF(image.left() + 150, handle.y()), Qt::NoButton,
            Qt::LeftButton);
        QCOMPARE(view->toPlainText(), u"text\n![](attachment:%1)"_s.arg(name));
        mouse(*view, QEvent::MouseMove, QPointF(image.left() + 100, handle.y()), Qt::NoButton,
            Qt::LeftButton);
        mouse(*view, QEvent::MouseButtonRelease, QPointF(image.left() + 100, handle.y()),
            Qt::LeftButton, Qt::NoButton);
        QCOMPARE(view->toPlainText(), u"text\n![|100](attachment:%1)"_s.arg(name));
        QCOMPARE(lineHeight(*view, 1), 50.0 + 2 * kMargin);
        QCOMPARE(view->selectedImage().blockNumber(), 1); // still selected, to go on
        view->undo();
        QCOMPARE(view->toPlainText(), u"text\n![](attachment:%1)"_s.arg(name));
        // Like any undo, it went to the change: its Markdown shows.
        QCOMPARE(view->textCursor().blockNumber(), 1);
        QVERIFY(!view->selectedImage().isValid());
        view->setTextCursor(QTextCursor(view->document()));

        // Widths are written as at 100% zoom, and never wider than the text.
        view->setZoom(200);
        click(*view, imageRect(*view, 1).center());
        const QRectF zoomed = imageRect(*view, 1);
        drag(*view, zoomed.bottomRight() - QPointF(4, 4),
            QPointF(zoomed.left() + 100, zoomed.bottom()));
        QCOMPARE(view->toPlainText(), u"text\n![|50](attachment:%1)"_s.arg(name));
        view->setZoom(100);
        click(*view, imageRect(*view, 1).center());
        const QRectF small = imageRect(*view, 1);
        drag(*view, small.bottomRight() - QPointF(4, 4), QPointF(5000, small.bottom()));
        const markdown::Image wide = *markdown::imageLine(
            view->document()->findBlockByNumber(1).text(), markdown::LineState::Normal);
        QVERIFY(wide.width > 50);
        QCOMPARE(view->imageDisplaySize(wide).width(), wide.width);
        QCOMPARE(imageRect(*view, 1).right(), small.left() + wide.width);
        QVERIFY(imageRect(*view, 1).right() <= view->viewport()->width());
    }

    void showsWhereAnImageCanBeResized()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        auto view = editor(u"text\n![](attachment:%1)"_s.arg(name));
        const QRectF image = imageRect(*view, 1);
        const QPointF handle = image.bottomRight() - QPointF(4, 4);
        mouse(*view, QEvent::MouseMove, handle, Qt::NoButton, Qt::NoButton);
        QCOMPARE(view->viewport()->cursor().shape(), Qt::ArrowCursor); // not selected yet
        click(*view, image.center());
        mouse(*view, QEvent::MouseMove, handle, Qt::NoButton, Qt::NoButton);
        QCOMPARE(view->viewport()->cursor().shape(), Qt::SizeFDiagCursor);
        mouse(*view, QEvent::MouseMove, QPointF(10, 5), Qt::NoButton, Qt::NoButton);
        QCOMPARE(view->viewport()->cursor().shape(), Qt::IBeamCursor);
    }

    void editsTheMarkdownOfAnImageOnDoubleClick()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        auto view = editor(u"text\n![](attachment:%1)"_s.arg(name));
        const QPointF centre = imageRect(*view, 1).center();
        click(*view, centre);
        mouse(*view, QEvent::MouseButtonDblClick, centre, Qt::LeftButton, Qt::LeftButton);
        mouse(*view, QEvent::MouseButtonRelease, centre, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(view->textCursor().blockNumber(), 1);
        QVERIFY(view->textCursor().atBlockEnd());
        QVERIFY(!view->selectedImage().isValid());
        QCOMPARE(lineHeight(*view, 1), lineHeight(*view, 0)); // its Markdown shows
    }

    void offersImageActionsInTheContextMenu()
    {
        const QString name = stored(filled(400, 200, Qt::red));
        auto view = editor(u"text\n![|100](attachment:%1)\nmore"_s.arg(name));
        chooseFromContextMenu(*view, imageRect(*view, 1).center(), u"&Original Size"_s);
        QCOMPARE(view->toPlainText(), u"text\n![](attachment:%1)\nmore"_s.arg(name));
        // Already at its own size.
        QStringList enabled;
        QTimer::singleShot(0, view.get(), [&enabled] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *action : menu->actions())
                    if (action->isEnabled() && !action->isSeparator())
                        enabled << action->text();
                menu->close();
            }
        });
        const QPoint centre = imageRect(*view, 1).center().toPoint();
        QContextMenuEvent again(
            QContextMenuEvent::Mouse, centre, view->viewport()->mapToGlobal(centre));
        QApplication::sendEvent(view->viewport(), &again);
        QCOMPARE(enabled,
            QStringList(
                {u"&Fit to Width"_s, u"&Copy Image"_s, u"&Save Image As…"_s, u"&Delete Image"_s}));

        view->resize(400, 500);
        chooseFromContextMenu(*view, imageRect(*view, 1).center(), u"&Fit to Width"_s);
        const markdown::Image fitted = *markdown::imageLine(
            view->document()->findBlockByNumber(1).text(), markdown::LineState::Normal);
        QVERIFY(fitted.width > 0 && fitted.width < 400);
        QCOMPARE(view->imageDisplaySize(fitted).width(), fitted.width);

        QApplication::clipboard()->clear();
        chooseFromContextMenu(*view, imageRect(*view, 1).center(), u"&Copy Image"_s);
        const QMimeData *copied = QApplication::clipboard()->mimeData();
        QVERIFY(copied);
        QCOMPARE(copied->data(u"image/png"_s), m_notebook->store->attachmentData(name).value());
        QCOMPARE(qvariant_cast<QImage>(copied->imageData()).size(), QSize(400, 200));

        chooseFromContextMenu(*view, imageRect(*view, 1).center(), u"&Delete Image"_s);
        QCOMPARE(view->toPlainText(), u"text\nmore"_s);

        // Elsewhere, the text's own menu.
        QTimer::singleShot(0, view.get(), [] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            QVERIFY(menu);
            QVERIFY(!menu->actions().isEmpty());
            for (QAction *action : menu->actions())
                QVERIFY(!action->text().contains(u"Image"_s));
            menu->close();
        });
        QContextMenuEvent event(
            QContextMenuEvent::Mouse, QPoint(30, 8), view->viewport()->mapToGlobal(QPoint(30, 8)));
        QApplication::sendEvent(view->viewport(), &event);
    }

    void copiesTheSelectedImage()
    {
        const QImage blue = filled(8, 4, Qt::blue);
        const QString name = m_images->add(blue);
        QCOMPARE(
            QImage::fromData(m_images->imageData(name)).size(), QSize(8, 4)); // not on disk yet
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(m_images->imageData(name), m_notebook->store->attachmentData(name).value());
        QVERIFY(m_images->imageData(u"0123456789abcdef.png"_s).isEmpty());

        auto view = editor(u"![](attachment:%1)\ntext"_s.arg(name));
        QTextCursor cursor = view->textCursor();
        cursor.movePosition(QTextCursor::End);
        view->setTextCursor(cursor);
        QApplication::clipboard()->clear();
        click(*view, imageRect(*view, 0).center());
        QTest::keyClick(view->viewport(), Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(qvariant_cast<QImage>(QApplication::clipboard()->mimeData()->imageData())
                     .pixelColor(1, 1),
            QColor(Qt::blue));
        QCOMPARE(view->toPlainText(), u"![](attachment:%1)\ntext"_s.arg(name));
    }

    void readsImagesOffTheMainThreadAtTheSizeShown()
    {
        const QString name = stored(filled(40, 30, Qt::red));
        QSignalSpy loaded(m_images.get(), &ImageStore::loaded);
        QVERIFY(m_images->pixmap(name, QSize(20, 15)).isNull()); // being read
        QTRY_COMPARE(loaded.size(), 1);
        QCOMPARE(loaded.constFirst().at(0).toString(), name);
        QCOMPARE(m_images->pixmap(name, QSize(20, 15)).size(), QSize(20, 15));
        QCOMPARE(loaded.size(), 1); // from memory now

        // Unknown or unreadable images are not read again and again.
        QVERIFY(m_images->pixmap(u"0123456789abcdef.png"_s, QSize(5, 5)).isNull());
        QVERIFY(m_notebook->db.exec(u"UPDATE attachments SET data = x'00'"_s));
        QVERIFY(m_images->pixmap(name, QSize(10, 7)).isNull());
        QTRY_COMPARE(loaded.size(), 2);
        QVERIFY(m_images->pixmap(name, QSize(10, 7)).isNull());
        QTest::qWait(50);
        QCOMPARE(loaded.size(), 2);
    }

    void showsANewImageBeforeItIsOnDisk()
    {
        const QString name = m_images->add(filled(40, 30, Qt::red));
        QCOMPARE(m_images->imageSize(name), QSize(40, 30));
        QSignalSpy loaded(m_images.get(), &ImageStore::loaded);
        std::ignore = m_images->pixmap(name, QSize(40, 30));
        QTRY_COMPARE(loaded.size(), 1);
        QCOMPARE(m_images->pixmap(name, QSize(40, 30)).toImage().pixelColor(1, 1), QColor(Qt::red));
        QVERIFY(m_images->add(QImage()).isEmpty());
        QVERIFY(m_images->add(QByteArray("not an image")).isEmpty());
    }
};

QTEST_MAIN(TestImages)
#include "tst_images.moc"
