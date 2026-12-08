// SPDX-License-Identifier: MIT
#pragma once

#include "Types.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

namespace inkwell {

class Database;

/// Reads and writes folders and pages through one Database connection.
///
/// NoteStore is cheap to construct and holds no state besides the connection,
/// so each thread can wrap its own Database in its own NoteStore.
/// The database must already be migrated to the latest schema.
class NoteStore
{
public:
    explicit NoteStore(Database &db);

    /// All folders not in the trash, ordered by parent and then position.
    [[nodiscard]] QList<Folder> folders() const;
    /// Metadata (without bodies) of all pages not in the trash, directly or
    /// with their folder, ordered by folder and then position.
    [[nodiscard]] QList<Page> pages() const;

    /// Creates a folder as the last child of @p parentId (kNoFolder for top level).
    std::optional<Folder> createFolder(FolderId parentId, const QString &name);
    bool renameFolder(FolderId id, const QString &name);
    /// Permanently deletes the folder together with all its subfolders and pages.
    bool deleteFolder(FolderId id);
    /// Moves a folder under @p parentId (kNoFolder for top level), to @p index
    /// among that parent's subfolders (clamped). Fails if @p parentId is the
    /// folder itself or inside it.
    bool moveFolder(FolderId id, FolderId parentId, int index);

    /// Creates an empty page as the last page of @p folderId.
    std::optional<Page> createPage(FolderId folderId, const QString &title);
    bool renamePage(PageId id, const QString &title);
    /// Permanently deletes the page.
    bool deletePage(PageId id);
    /// Moves a page into @p folderId, to @p index among that folder's pages
    /// (clamped). Also reorders a page within its own folder.
    bool movePage(PageId id, FolderId folderId, int index);

    /// Moves a folder, with everything in it, or a page to the trash. Trashed
    /// items keep their content, and their text can still be saved, but they
    /// are left out of folders(), pages() and search() until restored.
    bool trashFolder(FolderId id);
    bool trashPage(PageId id);
    /// The folders and pages in the trash, most recently trashed first. Items
    /// inside a trashed folder are listed only if they were trashed themselves.
    [[nodiscard]] QList<TrashItem> trash() const;
    /// Takes an item out of the trash and puts it at the end of its folder.
    /// Folders it was in that are in the trash too are restored with it.
    bool restore(TrashItem::Kind kind, qint64 id);
    /// Permanently deletes everything in the trash.
    bool emptyTrash();

    /// True for every page, also one in the trash.
    [[nodiscard]] bool pageExists(PageId id) const;
    [[nodiscard]] std::optional<QString> pageBody(PageId id) const;
    /// Stores @p body and bumps the page's updated_at. Fails for unknown pages.
    bool setPageBody(PageId id, const QString &body);

    /// Stores image @p data under @p attachment's name, replacing an image of
    /// the same name.
    bool addAttachment(const Attachment &attachment, const QByteArray &data);
    /// All stored images, without their data.
    [[nodiscard]] QList<Attachment> attachments() const;
    [[nodiscard]] std::optional<QByteArray> attachmentData(const QString &name) const;
    /// Permanently deletes the images stored before @p createdBefore
    /// (milliseconds since the Unix epoch) that no page shows, counting pages
    /// in the trash. Returns how many were deleted, or -1 on failure.
    int removeUnusedAttachments(qint64 createdBefore);

    /// Pages whose title or body contain every word of @p text, best first,
    /// with title matches ranked above body matches. Case and accents are
    /// ignored and the last word also matches as a prefix, for searching as
    /// you type. Any text is safe: it is never parsed as FTS5 syntax.
    [[nodiscard]] QList<SearchHit> search(const QString &text, int limit = 50) const;

    [[nodiscard]] QString lastError() const { return m_lastError; }
    /// The file of the database, for opening another connection to it.
    [[nodiscard]] QString databasePath() const;

private:
    bool rename(const QString &table, const QString &column, qint64 id, const QString &value);
    bool remove(const QString &table, qint64 id);
    bool moveToTrash(const QString &table, qint64 id);
    bool place(
        const QString &table, const QString &parentColumn, qint64 id, qint64 parentId, int index);
    bool fail(const QString &message) const;

    Database &m_db;
    mutable QString m_lastError;
};

} // namespace inkwell
