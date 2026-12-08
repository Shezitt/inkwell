// SPDX-License-Identifier: MIT
#include "TestNotebook.h"
#include "core/Session.h"
#include "ui/EditorArea.h"
#include "ui/EditorView.h"
#include "ui/MainWindow.h"
#include "ui/NavigationPane.h"
#include "ui/PageSearch.h"
#include "ui/PageTreeModel.h"
#include "ui/QuickSwitcher.h"
#include "ui/Theme.h"
#include "ui/TrashDialog.h"

#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QListView>
#include <QStatusBar>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>

using namespace Qt::StringLiterals;
using namespace inkwell;

class TestMainWindow : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<TestNotebook> m_notebook;

    static QAction *themeAction(const MainWindow &window, const QString &text)
    {
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->isCheckable() && action->text() == text)
                return action;
        }
        return nullptr;
    }

    static bool isDark(const QWidget *widget)
    {
        return widget->palette().color(QPalette::Base).lightness() < 100
            && widget->palette().color(QPalette::Text).lightness() > 155;
    }

    static bool isLight(const QWidget *widget)
    {
        return widget->palette().color(QPalette::Base).lightness() > 200
            && widget->palette().color(QPalette::Text).lightness() < 100;
    }

    QString title(PageId id) const
    {
        for (const Page &page : m_notebook->store->pages()) {
            if (page.id == id)
                return page.title;
        }
        return {};
    }

private slots:
    void init()
    {
        m_notebook = std::make_unique<TestNotebook>();
        QVERIFY(m_notebook->open());
    }

    void cleanup()
    {
        m_notebook.reset();
        theme::apply(Theme::System); // the theme is the whole application's
    }

    void restoresTabsFromSession()
    {
        const PageId a = m_notebook->newPage(u"alpha"_s);
        const PageId b = m_notebook->newPage(u"beta"_s);

        SessionState state;
        state.tabs = {{a, 3, 0}, {b, 1, 0}};
        state.currentTab = 1;
        state.expandedFolders = {m_notebook->folder};
        state.sidebarVisible = false;

        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);

        const SessionState captured = window.captureSession();
        QCOMPARE(captured.tabs, state.tabs);
        QCOMPARE(captured.currentTab, 1);
        QVERIFY(!captured.sidebarVisible);
        QVERIFY(!captured.windowGeometry.isEmpty());
    }

    void keepsCollapsedFoldersOfOpenTabsCollapsed()
    {
        // Notes/a and Other/Inner/b, both open in tabs, b current.
        NoteStore &store = *m_notebook->store;
        const PageId a = m_notebook->newPage(u"a"_s);
        const FolderId other = store.createFolder(kNoFolder, u"Other"_s)->id;
        const FolderId inner = store.createFolder(other, u"Inner"_s)->id;
        const PageId b = store.createPage(inner, u"b"_s)->id;

        SessionState state;
        state.tabs = {{a, 0, 0}, {b, 0, 0}};
        state.currentTab = 1;
        state.expandedFolders = {other}; // Notes and Inner were collapsed
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        auto *navigation = window.findChild<NavigationPane *>();
        auto *model = window.findChild<PageTreeModel *>();
        auto *tree = window.findChild<QTreeView *>();
        QCOMPARE(navigation->expandedFolders(), QList<FolderId> {other});
        QCOMPARE(window.captureSession().expandedFolders, QList<FolderId> {other});
        // The open page is still the one selected, inside its collapsed folder.
        QCOMPARE(tree->currentIndex(), model->pageIndex(b));

        // Switching tabs afterwards still shows where the page is.
        window.findChild<EditorArea *>()->setCurrentIndex(0);
        QVERIFY(tree->isExpanded(model->folderIndex(m_notebook->folder)));
        QCOMPARE(tree->currentIndex(), model->pageIndex(a));
    }

    void showsExistingFoldersAndPagesOnStartup()
    {
        // Everything already exists when the window is built, as on every
        // start after the first. Each row must take up space in the sidebar.
        const PageId page = m_notebook->newPage();
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        SessionState state;
        state.expandedFolders = {m_notebook->folder};
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        const QTreeView *view = window.findChild<NavigationPane *>()->view();
        const QModelIndex folder = view->model()->index(0, 0);
        const QModelIndex pageRow = view->model()->index(0, 0, folder);
        QCOMPARE(pageRow.data(PageTreeModel::IdRole).toLongLong(), page);
        QVERIFY(view->visualRect(folder).height() > 0);
        QVERIFY(view->visualRect(pageRow).top() >= view->visualRect(folder).bottom());
    }

    void opensPagesFromTheQuickSwitcher()
    {
        m_notebook->newPage(u"first"_s);
        const auto target = m_notebook->store->createPage(m_notebook->folder, u"Roadmap"_s);
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        QTest::keyClick(&window, Qt::Key_P, Qt::ControlModifier);
        auto *switcher = window.findChild<QuickSwitcher *>();
        QVERIFY(switcher->isVisible());
        QTest::keyClicks(switcher->input(), u"road"_s);
        QTest::keyClick(switcher->input(), Qt::Key_Return);

        QVERIFY(!switcher->isVisible());
        QCOMPARE(window.captureSession().tabs.size(), 1);
        QCOMPARE(window.captureSession().tabs.constFirst().page, target->id);
        QVERIFY(window.windowTitle().startsWith(u"Roadmap"_s));
        // Ready to type into the page.
        QTRY_VERIFY(qobject_cast<EditorView *>(QApplication::focusWidget()));
    }

    void closesCleanlyWithUnsavedEdits()
    {
        // As when saving fails and the user closes anyway: the editors still
        // hand over their text while the window is being destroyed.
        const PageId page = m_notebook->newPage();
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        auto window = std::make_unique<MainWindow>(*m_notebook->store, *m_notebook->writer);
        window->restoreSession(state);
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
        QTest::keyClicks(window->findChild<EditorArea *>()->editor(page), u"unsaved"_s);

        window.reset();
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(m_notebook->storedBody(page), u"unsaved"_s);
    }

    void searchesTextJustTypedAndJumpsToIt()
    {
        m_notebook->newPage(u"nothing here"_s);
        const PageId page = m_notebook->newPage(u"first line\n"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        // Typed a moment ago into an editor without focus, so neither the
        // autosave timer nor losing focus has saved it yet.
        window.findChild<NavigationPane *>()->view()->setFocus();
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);
        editor->moveCursor(QTextCursor::End);
        QTest::keyClicks(editor, u"the zebra crossed"_s);
        QVERIFY(editor->hasUnsavedChanges());

        QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        auto *search = window.findChild<PageSearch *>();
        QVERIFY(search->isVisible());
        QTest::keyClicks(search->input(), u"zebra"_s);
        QCOMPARE(search->results()->model()->rowCount(), 1);
        QTest::keyClick(search->input(), Qt::Key_Return);

        QCOMPARE(window.captureSession().tabs.constFirst().page, page);
        QCOMPARE(editor->textCursor().selectedText(), u"zebra"_s);
        QTRY_COMPARE(QApplication::focusWidget(), editor);
    }

    void trashingAnOpenPageKeepsItsUnsavedText()
    {
        const PageId page = m_notebook->newPage(u"saved"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);
        editor->moveCursor(QTextCursor::End);
        QTest::keyClicks(editor, u" and unsaved"_s);

        auto *navigation = window.findChild<NavigationPane *>();
        navigation->revealPage(page);
        navigation->trashSelected();

        QVERIFY(window.captureSession().tabs.isEmpty());
        QVERIFY(window.statusBar()->currentMessage().contains(u"Trash"_s));
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(m_notebook->storedBody(page), u"saved and unsaved"_s);
    }

    void restoresFromTheTrashWindow()
    {
        const PageId page = m_notebook->newPage(u"text"_s);
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        auto *navigation = window.findChild<NavigationPane *>();
        navigation->revealPage(page);
        navigation->trashSelected();
        QVERIFY(!window.findChild<PageTreeModel *>()->pageIndex(page).isValid());

        // The trash opens as a modal dialog; restore from it, then close it.
        bool restored = false;
        QTimer::singleShot(0, &window, [&restored] {
            auto *dialog = qobject_cast<TrashDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->items()->selectAll();
            dialog->restoreSelected();
            restored = true;
            dialog->reject();
        });
        navigation->showTrashAction()->trigger();

        QVERIFY(restored);
        QVERIFY(window.findChild<PageTreeModel *>()->pageIndex(page).isValid());
        QVERIFY(m_notebook->store->trash().isEmpty());
    }

    void remembersWhetherMarkdownIsHighlighted()
    {
        const PageId page = m_notebook->newPage(u"# Title"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        state.markdownHighlighting = false;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);
        QVERIFY(!editor->markdownHighlighting());
        QVERIFY(!window.captureSession().markdownHighlighting);

        QAction *toggle = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->text().remove(u'&') == u"Markdown Highlighting"_s)
                toggle = action;
        }
        QVERIFY(toggle && toggle->isCheckable());
        QVERIFY(!toggle->isChecked());
        toggle->trigger();
        QVERIFY(editor->markdownHighlighting());
        QVERIFY(window.captureSession().markdownHighlighting);
    }

    void remembersWhetherMarkdownSyntaxIsHidden()
    {
        const PageId page = m_notebook->newPage(u"**bold**"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        state.hideMarkdownSyntax = false;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);
        QVERIFY(!editor->hidesMarkdownSyntax());
        QVERIFY(!window.captureSession().hideMarkdownSyntax);

        QAction *hide = nullptr;
        QAction *highlight = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->text().remove(u'&') == u"Hide Markdown Syntax"_s)
                hide = action;
            if (action->text().remove(u'&') == u"Markdown Highlighting"_s)
                highlight = action;
        }
        QVERIFY(hide && hide->isCheckable() && highlight);
        QVERIFY(!hide->isChecked());
        hide->trigger();
        QVERIFY(editor->hidesMarkdownSyntax());
        QVERIFY(window.captureSession().hideMarkdownSyntax);

        // Only highlighted Markdown can be hidden.
        QVERIFY(hide->isEnabled());
        highlight->trigger();
        QVERIFY(!hide->isEnabled());
        highlight->trigger();
        QVERIFY(hide->isEnabled());
    }

    void renamesTheOpenPageWithF2()
    {
        const PageId page = m_notebook->newPage(u"text"_s);
        SessionState state;
        state.tabs = {{page, 2, 0}};
        state.currentTab = 0;
        state.sidebarVisible = false;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        EditorArea *editors = window.findChild<EditorArea *>();
        EditorView *editor = editors->editor(page);
        editor->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), editor);

        // While typing in the page, F2 edits its name in the sidebar, which shows.
        QTest::keyClick(editor, Qt::Key_F2);
        auto *name = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(name);
        QCOMPARE(name->text(), u"Page"_s);
        QVERIFY(window.findChild<NavigationPane *>()->isVisible());
        QCOMPARE(editor->toPlainText(), u"text"_s); // F2 typed nothing

        name->selectAll();
        QTest::keyClicks(name, u"Renamed"_s);
        QTest::keyClick(name, Qt::Key_Return);
        QTRY_COMPARE(title(page), u"Renamed"_s); // committed when idle
        QCOMPARE(editors->findChild<QTabWidget *>()->tabText(0), u"Renamed"_s);
        // Typing goes on in the page, where it was.
        QTRY_COMPARE(QApplication::focusWidget(), editor);
        QCOMPARE(editor->textCursor().position(), 2);

        // Escape keeps the name, and returns to the page too.
        QTest::keyClick(editor, Qt::Key_F2);
        name = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(name);
        QTest::keyClick(name, Qt::Key_Escape);
        QCOMPARE(title(page), u"Renamed"_s);
        QTRY_COMPARE(QApplication::focusWidget(), editor);

        // In the sidebar, F2 renames what is selected there, such as a folder.
        auto *tree = window.findChild<NavigationPane *>()->view();
        tree->setFocus();
        tree->setCurrentIndex(tree->model()->index(0, 0));
        QTest::keyClick(tree, Qt::Key_F2);
        name = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(name);
        QCOMPARE(name->text(), u"Notes"_s);
    }

    void zoomsWithTheKeyboard()
    {
        const PageId page = m_notebook->newPage(u"text"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);

        QTest::keyClick(&window, Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(editor->zoom(), 110);
        QCOMPARE(window.statusBar()->currentMessage(), u"Zoom: 110%"_s);
        QTest::keyClick(&window, Qt::Key_Plus, Qt::ControlModifier);
        QCOMPARE(editor->zoom(), 125);
        QTest::keyClick(&window, Qt::Key_Minus, Qt::ControlModifier);
        QCOMPARE(editor->zoom(), 110);
        QCOMPARE(window.captureSession().zoom, 110);
        QTest::keyClick(&window, Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(editor->zoom(), 100);
        QCOMPARE(window.captureSession().zoom, 100);
    }

    void restoresTheZoom()
    {
        const PageId page = m_notebook->newPage(u"text"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        state.zoom = 150;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        QCOMPARE(window.findChild<EditorArea *>()->editor(page)->zoom(), 150);
        QCOMPARE(window.captureSession().zoom, 150);
        QVERIFY(window.statusBar()->currentMessage().isEmpty()); // not announced at startup
    }

    void switchesTheThemeFromTheViewMenu()
    {
        const PageId page = m_notebook->newPage(u"text"_s);
        SessionState state;
        state.tabs = {{page, 0, 0}};
        state.currentTab = 0;
        const QPalette system = QApplication::palette();
        const QString style = QApplication::style()->name();
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        EditorView *editor = window.findChild<EditorArea *>()->editor(page);
        QAction *followSystem = themeAction(window, u"Follow &System"_s);
        QAction *light = themeAction(window, u"&Light"_s);
        QAction *dark = themeAction(window, u"&Dark"_s);
        QVERIFY(followSystem && light && dark);
        QVERIFY(followSystem->isChecked());
        QCOMPARE(window.captureSession().theme, Theme::System);

        dark->trigger();
        QVERIFY(dark->isChecked());
        QVERIFY(!followSystem->isChecked());
        QTRY_VERIFY(isDark(editor));
        QTRY_VERIFY(isDark(editor->viewport()));
        QTRY_VERIFY(window.palette().color(QPalette::Window).lightness() < 100);
        QCOMPARE(window.captureSession().theme, Theme::Dark);

        light->trigger();
        QTRY_VERIFY(isLight(editor));
        QTRY_VERIFY(window.palette().color(QPalette::Window).lightness() > 200);
        QCOMPARE(window.captureSession().theme, Theme::Light);

        followSystem->trigger();
        QCOMPARE(QApplication::palette(), system);
        QTRY_COMPARE(editor->palette().color(QPalette::Base), system.color(QPalette::Base));
        QCOMPARE(QApplication::style()->name(), style);
        QCOMPARE(window.captureSession().theme, Theme::System);
    }

    void restoresTheTheme()
    {
        SessionState state;
        state.theme = Theme::Dark;
        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        QVERIFY(themeAction(window, u"&Dark"_s)->isChecked());
        QTRY_VERIFY(isDark(&window));
        QCOMPARE(window.captureSession().theme, Theme::Dark);
    }

    void deletesUnusedImagesAtStartup()
    {
        NoteStore &store = *m_notebook->store;
        QVERIFY(store.addAttachment({u"aaaaaaaaaaaaaaaa.png"_s, u"image/png"_s, 1, 1}, "x"));
        QVERIFY(store.addAttachment({u"bbbbbbbbbbbbbbbb.png"_s, u"image/png"_s, 1, 1}, "x"));
        m_notebook->newPage(u"![](attachment:aaaaaaaaaaaaaaaa.png)"_s);
        QTest::qWait(2); // stored before the window starts

        MainWindow window(*m_notebook->store, *m_notebook->writer);
        QVERIFY(m_notebook->writer->flush(5000));
        QCOMPARE(store.attachments(),
            (QList<Attachment> {{u"aaaaaaaaaaaaaaaa.png"_s, u"image/png"_s, 1, 1}}));
    }

    void skipsTabsOfMissingPages()
    {
        const PageId kept = m_notebook->newPage();
        SessionState state;
        state.tabs = {{4242, 0, 0}, {kept, 0, 0}};
        state.currentTab = 0;

        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);
        QCOMPARE(window.captureSession().tabs, (QList<TabState> {{kept, 0, 0}}));
    }

    void persistsSessionWithoutClosing()
    {
        // No clean shutdown: the session must reach the disk on its own, so a
        // crash still reopens the same tabs.
        const PageId page = m_notebook->newPage(u"text"_s);
        SessionState state;
        state.tabs = {{page, 2, 0}};
        state.currentTab = 0;

        MainWindow window(*m_notebook->store, *m_notebook->writer);
        window.restoreSession(state);

        QTRY_COMPARE_WITH_TIMEOUT(session::load(m_notebook->db).tabs, state.tabs, 5000);
    }
};

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
