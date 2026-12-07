#pragma once

#include "build.h"
#include "debugger.h"
#include "editor.h"
#include "form_designer.h"
#include "terminal.h"

#include <QSettings>
#include <QSet>
#include <QTemporaryDir>
#include <gtk/gtk.h>
#include <array>
#include <memory>
#include <vector>
#include <thread>

class Window final : public QObject {
public:
    Window(GtkApplication *application, Builder &builder, Debugger &debugger);
    ~Window() override;
    void present() const;
    void openArgument(const QString &argument);
    GtkWindow *native() const { return GTK_WINDOW(window_); }

private:
    enum class Launch { None, Run, Debug, Form };
    enum class PanelId { Project, Debugger, Output };
    struct Panel {
        GtkWidget *root = nullptr;
        GtkWidget *body = nullptr;
        GtkWidget *dock = nullptr;
        GtkWidget *floating = nullptr;
        bool start = true;
        bool visible = true;
        int thickness = 0;
        bool restoreThickness = false;
    };
    struct ProjectOptions {
        QString command;
        QString executable;
        QString arguments;
        QString compiler = "g++";
        QString standard = "c++20";
    };

    QVariant projectValue(const QString &key, const QVariant &fallback = {}) const;
    void setProjectValue(const QString &key, const QVariant &value);
    void saveProjectState();
    void restoreProjectState();
    void rememberDockSize(Panel &panel);
    void scheduleDockLayout();
    void saveFloatingGeometry(PanelId id);
    void restoreFloatingGeometry(PanelId id);
    QString relativeProjectPath(const QString &path) const;
    static bool isCpp(const QString &path);
    static bool isTranslationUnit(const QString &path);
    void makeActions();
    void makeLayout();
    void updateMenuIcons();
    GtkWidget *makePalette();
    void setSidebarSectionCollapsed(bool components, bool collapsed);
    void updateSidebarSections();
    void newForm();
    bool openForm(const QString &path);
    void openPath(const QString &path);
    FormDesigner *currentForm() const;
    bool saveForm(FormDesigner &form);
    void closeForm(FormDesigner *form);
    void removeForm(FormDesigner *form);
    bool hasUnsavedDocuments() const;
    void updateFormTab(FormDesigner &form);
    bool editFormEvent(FormDesigner &form, const forms::Control &control);
    void exportForm(FormDesigner &form);
    void runForm(const QString &path);
    QStringList projectForms() const;
    void insertOpenWindow();
    std::optional<forms::Source> readFormSource(const QString &path);
    std::optional<QList<forms::Source>> formDependencies(const forms::Source &entry);
    GtkWidget *makePanel(PanelId id, const char *name, GtkWidget *body, GtkWidget *dock, bool start);
    void attach(Panel &panel);
    void showPanel(PanelId id, bool visible);
    void floatPanel(PanelId id);
    void action(const QString &name, std::function<void()> callback,
                std::initializer_list<const char *> keys = {});
    void enable(const char *name, bool enabled);
    GtkWidget *tool(const char *action, const char *label, const char *hint, const char *iconName, bool showLabel);
    void updateActions();
    void updateStatus();
    void choose(GtkFileChooserAction mode, const char *title, const QString &suggestion,
                std::function<void(QString)> callback);
    void confirm(const QString &prompt, std::function<void()> save, std::function<void()> discard);
    void notice(const QString &message);
    void newFile();
    void setProject(const QString &directory, const QString &entry = {});
    void activateProject(const QString &directory, const QString &entry);
    void newProject();
    void createProject(const QString &directory, const QMap<QString, QByteArray> &files, const QString &entry);
    void refreshProject();
    void populate(GtkWidget *container, const QString &directory, int depth);
    void setupProjectTree(GtkWidget *heading);
    void bindProjectTreeRow(GtkWidget *row, const QString &path, GtkWidget *folder = nullptr);
    void updateProjectConflictMarkers();
    void selectProjectItems(const QString &path, GdkModifierType modifiers = {});
    void updateProjectSelection();
    void showProjectMenu(const QString &path, GtkWidget *anchor, double x, double y);
    void closeProjectMenu();
    void editProjectName(const QString &path, bool rename);
    void cancelProjectName();
    void copyProjectItems(bool cut);
    void pasteProjectItems(const QString &directory);
    void deleteProjectItems();
    bool transferProjectItems(QStringList paths, const QString &directory, bool move);
    bool renameProjectItem(const QString &source, const QString &destination, QString &error);
    void updateProjectPaths(const QString &source, const QString &destination);
    void refreshProjectItems();
    bool projectItemExists(const QString &path) const;
    QString projectDirectory(const QString &path) const;
    void rebindEditorPath(Editor &editor, const QString &previous, const QString &destination);
    Editor *openFile(const QString &file);
    void saveAs(Editor *editor);
    bool save(Editor &editor);
    bool saveAll();
    void closeEditor(Editor *editor);
    void removeEditor(Editor *editor);
    Editor *current() const;
    void updateTab(Editor &editor);
    void updateBreakpoints();
    void find(bool backwards = false);
    GtkWidget *makeProjectSidebar(GtkWidget *project);
    void showProjectSearch();
    void openProjectSearchPanel();
    void searchInDirectory(const QString &directory);
    void setProjectSearchDirectory(const QString &directory);
    void startProjectSearch();
    void resetProjectSearch();
    struct SearchHit;
    void openSearchHit(const SearchHit &hit);
    GtkWidget *makeGitPanel();
    void showGitPanel();
    void refreshGit();
    void resetGit();
    void checkGitConflicts();
    void openGitConflict(const QString &path);
    enum class GitOperation { Commit, Discard };
    void updateGitActions();
    void showGitCommitDialog();
    void showGitDiscardDialog(const QString &path = {}, const QString &previous = {});
    void runGitOperation(GitOperation operation, const QString &message, const QString &path = {});
    void showGitFileMenu(GtkWidget *row, double x, double y, const QString &path, const QString &previous);
    void closeGitFileMenu();
    void reloadGitFiles(const QStringList &paths);
    void openGitDiff(const QString &root, const QString &path, const QString &previous, bool added);
    void closeGitDiff();
    bool gitVisible() const;
    void goToLine();
    void formatCode();
    void formattingSettings();
    void appearanceSettings();
    void applyAppearance();
    GtkWidget *icon(const QString &role, int size = 20) const;
    GtkWidget *iconButton(const QString &role) const;
    void markProjectFile();
    void projectSettings();
    void build(Launch launch);
    BuildPlan buildPlan() const;
    void buildCompleted(bool ok, QString binary);
    void startProgram(Launch launch, const QString &binary);
    void appendLog(const QString &text);
    void jumpToDiagnostic(int line);
    void showVariables(const QVariantList &variables);
    void showStack(const QVariantList &frames);
    void selectLocation(const QString &file, int line);
    void addWatch();
    void refreshWatches();

    GtkApplication *application_;
    Builder &builder_;
    Debugger &debugger_;
    void rememberRecent(GMenu *menu, const char *key, const QString &path);
    void populateRecent(GMenu *menu, const char *key);
    GMenu *recentFiles_ = nullptr;
    GtkWidget *menuBar_ = nullptr;
    GtkWidget *mainToolbar_ = nullptr;
    GMenu *recentProjects_ = nullptr;
    std::optional<forms::Control> componentClipboard_;
    QSettings settings_;
    std::unique_ptr<QSettings> projectState_;
    QSet<QString> expandedFolders_;
    guint dockLayoutTick_ = 0;
    double restoreTreeScroll_ = -1;
    bool restoringLayout_ = false;
    bool layoutAllocated_ = false;
    QProcess *formatProcess_ = nullptr;
    GtkCssProvider *appearanceStyle_ = nullptr;
    QString iconPack_ = "System";
    QString treeActivePath_;
    QSet<QString> treeSelection_;
    QString treeAnchor_;
    GtkWidget *projectMenu_ = nullptr;
    GtkWidget *treeNameEntry_ = nullptr;
    GtkWidget *treeRenamedRow_ = nullptr;
    GdkContentProvider *projectCut_ = nullptr;
    Completion completion_;
    QString project_;
    ProjectOptions options_;
    QString buildDirectory_;
    QString searchText_, searchDirectory_;
    std::jthread searchWorker_;
    std::jthread gitWorker_, gitDiffWorker_, gitOperationWorker_;
    unsigned gitGeneration_ = 0, gitDiffGeneration_ = 0;
    GtkWidget *gitMode_ = nullptr, *gitStatus_ = nullptr, *gitFiles_ = nullptr, *gitDiff_ = nullptr;
    GtkWidget *gitRefresh_ = nullptr, *gitDiscard_ = nullptr, *gitCommit_ = nullptr, *gitFileMenu_ = nullptr;
    QString gitRoot_;
    QSet<QString> gitConflicts_;
    guint gitConflictPoll_ = 0;
    bool gitConflictCheckRunning_ = false;
    bool gitHasChanges_ = false, gitOperationRunning_ = false;
    unsigned searchGeneration_ = 0;
    GtkWidget *sidebarStack_ = nullptr, *projectMode_ = nullptr, *searchMode_ = nullptr;
    GtkWidget *searchEntry_ = nullptr, *searchPartial_ = nullptr, *searchList_ = nullptr, *searchStatus_ = nullptr;
    GtkWidget *searchScopeRow_ = nullptr, *searchScopeLabel_ = nullptr;
    Launch pendingLaunch_ = Launch::None;
    bool closing_ = false;
    bool lineHighlighting_ = true;
    GtkWidget *window_;
    GtkWidget *notebook_;
    GtkWidget *editorArea_;
    GtkWidget *welcome_;
    GtkWidget *files_;
    GtkWidget *projectScroll_;
    GtkWidget *paletteSplit_ = nullptr;
    GtkWidget *paletteItems_ = nullptr;
    GtkWidget *projectContents_ = nullptr, *paletteContents_ = nullptr;
    GtkWidget *projectCollapse_ = nullptr, *paletteCollapse_ = nullptr;
    bool treeCollapsed_ = false, paletteCollapsed_ = false;
    int paletteSplitPending_ = -2;
    GtkWidget *projectName_;
    GtkWidget *outputTabs_;
    GtkWidget *log_;
    GtkWidget *variables_;
    GtkWidget *stack_;
    GtkWidget *watchList_ = nullptr;
    GtkWidget *state_ = nullptr;
    GtkWidget *statusPosition_;
    GtkWidget *statusFile_;
    std::array<Panel, 3> panels_;
    std::unique_ptr<QTemporaryDir> formRunDirectory_;
    Terminal shell_;
    Terminal program_;
    std::vector<std::unique_ptr<Editor>> editors_;
    std::vector<std::unique_ptr<FormDesigner>> forms_;
    QMap<QString, QList<int>> retainedBreakpoints_;
    QStringList watches_;
    unsigned watchVersion_ = 0;
    bool executionActive_ = false;
};

