// SPDX-License-Identifier: MIT
#include "ImageStore.h"

#include "core/BackgroundWriter.h"
#include "core/Database.h"
#include "core/NoteStore.h"

#include <QBuffer>
#include <QImageReader>
#include <QRandomGenerator>
#include <QThread>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace inkwell {

namespace {

/// How much memory shown images may take, in KiB.
constexpr int kPixmapBudgetKiB = 128 * 1024;

QString cacheKey(const QString &name, const QSize &size)
{
    return u"%1@%2x%3"_s.arg(name).arg(size.width()).arg(size.height());
}

int costKiB(const QSize &size)
{
    const qint64 bytes = qint64(size.width()) * size.height() * 4;
    return int(std::clamp<qint64>(bytes / 1024, 1, kPixmapBudgetKiB));
}

QImage decode(QByteArray data, const QSize &size)
{
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    if (size.isValid() && size != reader.size())
        reader.setScaledSize(size); // smooth, and cheaper than scaling after
    return reader.read();
}

} // namespace

/// Reads images on the loader thread, through a connection of its own.
class ImageLoader : public QObject
{
    Q_OBJECT

public:
    explicit ImageLoader(QString databasePath)
        : m_path(std::move(databasePath))
    { }

    void load(const QString &key, const QString &name, const QSize &size, const QByteArray &data,
        const QImage &image)
    {
        QImage result;
        if (!image.isNull()) {
            result = image.size() == size
                ? image
                : image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        } else if (!data.isEmpty()) {
            result = decode(data, size);
        } else if (NoteStore *store = this->store()) {
            if (const auto stored = store->attachmentData(name))
                result = decode(*stored, size);
        }
        emit loaded(key, name, result);
    }

signals:
    void loaded(const QString &key, const QString &name, const QImage &image);

private:
    NoteStore *store()
    {
        if (!m_store) {
            m_db = std::make_unique<Database>();
            if (!m_db->open(m_path))
                return nullptr;
            m_store = std::make_unique<NoteStore>(*m_db);
        }
        return m_store.get();
    }

    QString m_path;
    std::unique_ptr<Database> m_db;
    std::unique_ptr<NoteStore> m_store;
};

ImageStore::ImageStore(NoteStore &store, BackgroundWriter &writer, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_writer(writer)
    , m_pixmaps(kPixmapBudgetKiB)
    , m_thread(new QThread(this))
    , m_loader(new ImageLoader(store.databasePath()))
{
    for (const Attachment &attachment : store.attachments())
        m_sizes.insert(attachment.name, QSize(attachment.width, attachment.height));

    m_thread->setObjectName(u"inkwell-images"_s);
    m_loader->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_loader, &QObject::deleteLater);
    connect(this, &ImageStore::loadRequested, m_loader, &ImageLoader::load);
    connect(m_loader, &ImageLoader::loaded, this, &ImageStore::onLoaded);
    // Once on disk, an image is read from there, like any other.
    connect(&m_writer, &BackgroundWriter::attachmentSaved, this,
        [this](const QString &name) { m_unsaved.remove(name); });
    m_thread->start();
}

ImageStore::~ImageStore()
{
    m_thread->quit();
    m_thread->wait();
}

QSize ImageStore::imageSize(const QString &name) const
{
    return m_sizes.value(name);
}

QString ImageStore::add(const QByteArray &data)
{
    QByteArray copy = data;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format();
    // Only the size is read here, from the header.
    const QSize size = reader.size();
    static const QHash<QByteArray, std::pair<QString, QString>> kept {
        {"png", {u"png"_s, u"image/png"_s}},
        {"jpeg", {u"jpg"_s, u"image/jpeg"_s}},
        {"gif", {u"gif"_s, u"image/gif"_s}},
        {"webp", {u"webp"_s, u"image/webp"_s}},
    };
    const auto it = kept.constFind(format);
    if (it == kept.cend() || !size.isValid())
        return add(reader.read()); // another format: convert it

    const QString name = remember(it->first, size);
    m_unsaved.insert(name, {data, {}});
    m_writer.saveAttachment(
        {name, it->second, size.width(), size.height()}, [data] { return data; });
    return name;
}

QString ImageStore::add(const QImage &image)
{
    if (image.isNull())
        return {};
    const QString name = remember(u"png"_s, image.size());
    m_unsaved.insert(name, {{}, image});
    m_writer.saveAttachment({name, u"image/png"_s, image.width(), image.height()}, [image] {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
            return QByteArray();
        return png;
    });
    return name;
}

QString ImageStore::remember(const QString &extension, const QSize &size)
{
    QString name;
    do {
        const auto random = qulonglong(QRandomGenerator::global()->generate64());
        name = u"%1.%2"_s.arg(random, 16, 16, QChar(u'0')).arg(extension);
    } while (m_sizes.contains(name));
    m_sizes.insert(name, size);
    return name;
}

QByteArray ImageStore::imageData(const QString &name) const
{
    if (const auto unsaved = m_unsaved.constFind(name); unsaved != m_unsaved.cend()) {
        if (!unsaved->data.isEmpty())
            return unsaved->data;
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        unsaved->image.save(&buffer, "PNG");
        return png;
    }
    if (!m_sizes.contains(name))
        return {};
    return m_store.attachmentData(name).value_or(QByteArray());
}

QPixmap ImageStore::pixmap(const QString &name, const QSize &size)
{
    if (!size.isValid() || !m_sizes.contains(name))
        return {};
    const QString key = cacheKey(name, size);
    if (const QPixmap *cached = m_pixmaps.object(key))
        return *cached;
    if (m_loading.contains(key) || m_unreadable.contains(key))
        return {};
    m_loading.insert(key);
    const Unsaved unsaved = m_unsaved.value(name);
    emit loadRequested(key, name, size, unsaved.data, unsaved.image);
    return {};
}

void ImageStore::onLoaded(const QString &key, const QString &name, const QImage &image)
{
    m_loading.remove(key);
    if (image.isNull())
        m_unreadable.insert(key);
    else
        m_pixmaps.insert(key, new QPixmap(QPixmap::fromImage(image)), costKiB(image.size()));
    emit loaded(name);
}

} // namespace inkwell

#include "ImageStore.moc"
