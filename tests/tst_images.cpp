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
#include <QImage>
#include <QMimeData>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextLayout>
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
