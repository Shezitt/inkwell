// SPDX-License-Identifier: MIT
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QSize>
#include <QString>

class QThread;

namespace inkwell {

class BackgroundWriter;
class ImageLoader;
class NoteStore;

/// The images pages show, for every editor of a notebook.
///
/// It knows the size of every image from the start, so that pages are laid
/// out at once, but reads an image only when it is shown: on a thread of
/// its own, which also scales it to the size it is shown at. Recently shown
/// images stay in memory, within a budget.
///
/// New images are named and handed to the BackgroundWriter, which stores
/// them before any page that shows them. Until they are on disk, they are
/// shown from memory.
class ImageStore : public QObject
{
    Q_OBJECT

public:
    ImageStore(NoteStore &store, BackgroundWriter &writer, QObject *parent = nullptr);
    ~ImageStore() override;

    /// The size of image @p name in pixels; invalid for an image not stored.
    [[nodiscard]] QSize imageSize(const QString &name) const;

    /// Stores an image in a file format, such as the bytes of a PNG file, and
    /// returns its name. PNG, JPEG, GIF and WebP data is stored as it is;
    /// other formats are converted to PNG. Returns an empty name if @p data
    /// is not an image.
    QString add(const QByteArray &data);
    /// Stores @p image as PNG, encoded on the writer thread, and returns its
    /// name. Returns an empty name for a null image.
    QString add(const QImage &image);

    /// The data of image @p name, as stored: the bytes of its file, such as a
    /// PNG. Read on the calling thread, for copying or saving it. Empty if it
    /// is not stored.
    [[nodiscard]] QByteArray imageData(const QString &name) const;

    /// Image @p name scaled to @p size, in device pixels. Null while it is
    /// read, after which loaded() is emitted, and for an image that cannot
    /// be read.
    [[nodiscard]] QPixmap pixmap(const QString &name, const QSize &size);

signals:
    /// An image asked for with pixmap() is ready, or turned out unreadable.
    void loaded(const QString &name);
    /// Asks the loader thread to read an image.
    void loadRequested(const QString &key, const QString &name, const QSize &size,
        const QByteArray &data, const QImage &image);

private:
    /// An image not on disk yet: its file data, or for one to be encoded,
    /// the image itself.
    struct Unsaved
    {
        QByteArray data;
        QImage image;
    };

    /// Picks a new name for an image of @p size and remembers the size.
    QString remember(const QString &extension, const QSize &size);
    void onLoaded(const QString &key, const QString &name, const QImage &image);

    NoteStore &m_store;
    BackgroundWriter &m_writer;
    QHash<QString, QSize> m_sizes;
    QHash<QString, Unsaved> m_unsaved;
    QCache<QString, QPixmap> m_pixmaps; ///< by name and size; costs in KiB
    QSet<QString> m_loading; ///< keys asked for and not loaded yet
    QSet<QString> m_unreadable; ///< keys that could not be read
    QThread *m_thread;
    ImageLoader *m_loader;
};

} // namespace inkwell
