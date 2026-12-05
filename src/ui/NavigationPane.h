// SPDX-License-Identifier: MIT
#pragma once

#include "core/Types.h"

#include <QList>
#include <QWidget>

class QAction;
class QTreeView;

namespace inkwell {

class PageTreeModel;

/// Sidebar with the tree of folders and pages and the actions to manage them.
class NavigationPane : public QWidget
{
    Q_OBJECT

public:
    explicit NavigationPane(PageTreeModel *model, QWidget *parent = nullptr);

    [[nodiscard]] QTreeView *view() const { return m_view; }
    [[nodiscard]] QAction *newPageAction() const { return m_newPage; }
    [[nodiscard]] QAction *newFolderAction() const { return m_newFolder; }
    /// Opens the trash; shown as a button at the bottom of the pane.
    [[nodiscard]] QAction *showTrashAction() const { return m_showTrash; }

    /// Selects @p id in the tree, expanding its folders, without emitting pageActivated().
    void revealPage(PageId id);
    /// Selects @p id in the tree as is: inside a collapsed folder it stays hidden.
    void selectPage(PageId id);
    /// Reveals page @p id and starts renaming it; pageNamed() follows.
    void renamePage(PageId id);

    [[nodiscard]] QList<FolderId> expandedFolders() const;
    void setExpandedFolders(const QList<FolderId> &ids);

public slots:
    /// Creates a top-level folder and starts renaming it.
    void createFolder();
    /// Creates a folder inside the selected folder and starts renaming it.
    void createSubfolder();
    /// Creates a page next to the selection, opens it and starts renaming it.
    void createPage();
    void renameSelected();
    /// Moves the selected page or folder to the trash, without asking: it can be restored.
    void trashSelected();
    /// Moves the selected item one place up or down within its folder.
    void moveSelectedUp();
    void moveSelectedDown();

signals:
    void pageActivated(inkwell::PageId id);
    /// The user finished naming a page from createPage() or renamePage(), or
    /// cancelled it.
    void pageNamed(inkwell::PageId id);
    void expansionChanged();
    /// An item named @p name was moved to the trash from the sidebar.
    void movedToTrash(const QString &name);

private:
    void showContextMenu(const QPoint &pos);
    void activate(const QModelIndex &index);
    void startRenaming(const QModelIndex &index);
    void updateActions();
    void moveSelected(int delta);

    PageTreeModel *m_model;
    QTreeView *m_view;
    QAction *m_newPage;
    QAction *m_newFolder;
    QAction *m_newSubfolder;
    QAction *m_rename;
    QAction *m_delete;
    QAction *m_moveUp;
    QAction *m_moveDown;
    QAction *m_showTrash;
    PageId m_namingPage = 0;
    QList<FolderId> m_expandedBeforeReset;
};

} // namespace inkwell
