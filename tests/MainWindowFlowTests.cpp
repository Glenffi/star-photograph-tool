#include "app/MainWindow.h"
#include "i18n/AppLocalization.h"
#include "ui/ParamsPanel.h"
#include "ui/PreviewPanel.h"
#include "ui/ProjectPanel.h"
#include "ui/StyleTokens.h"
#include "ui/Toolbar.h"
#include "workers/ExportWorker.h"
#include "workers/ProcessingWorker.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>

#ifdef Q_OS_WIN
#include <QUuid>
#include <qt_windows.h>
#endif

#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>

#if defined(Q_OS_MACOS) && defined(QT_SHARED)
// Redirect explicit settings constructors in this test executable only.
// CFPreferences does not respect QSettings::setPath(NativeFormat) on macOS.
QT_BEGIN_NAMESPACE
QSettings::QSettings(const QString& organization, const QString& application, QObject* parent)
    : QSettings(IniFormat, UserScope, organization, application, parent) {}
QT_END_NAMESPACE
#endif

namespace {

void check(bool condition, const QString& message) {
    if (!condition) throw std::runtime_error(message.toUtf8().constData());
}

template <typename T>
T& child(QObject& parent, const char* name = nullptr) {
    auto* found = parent.findChild<T*>(QString::fromLatin1(name));
    check(found, QStringLiteral("Missing %1: %2").arg(T::staticMetaObject.className(), name));
    return *found;
}

bool waitFor(const std::function<bool()>& condition) {
    if (condition()) return true;
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (condition()) loop.quit();
    });
    poll.start(10);
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    loop.exec();
    return condition();
}

#ifdef Q_OS_WIN
class TestRegistry {
public:
    void install() {
        m_name = (QStringLiteral("Software\\NebulensWindowTests-") +
                  QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        check(RegCreateKeyExW(HKEY_CURRENT_USER, m_name.c_str(), 0, nullptr,
                              REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr,
                              &m_key, nullptr) == ERROR_SUCCESS,
              "Cannot create an isolated settings key");
        m_user = RegOverridePredefKey(HKEY_CURRENT_USER, m_key) == ERROR_SUCCESS;
        m_system = RegOverridePredefKey(HKEY_LOCAL_MACHINE, m_key) == ERROR_SUCCESS;
        check(m_user && m_system, "Cannot isolate the native settings registry");
    }

    ~TestRegistry() {
        if (m_system) RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
        if (m_user) RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (m_key) {
            RegCloseKey(m_key);
            RegDeleteTreeW(HKEY_CURRENT_USER, m_name.c_str());
        }
    }

private:
    std::wstring m_name;
    HKEY m_key = nullptr;
    bool m_user = false;
    bool m_system = false;
};
#endif

void configureSettings(const QDir& root) {
    const QString user = root.filePath("user-settings");
    for (const auto format : {QSettings::IniFormat, QSettings::NativeFormat}) {
        QSettings::setPath(format, QSettings::UserScope, user);
        QSettings::setPath(format, QSettings::SystemScope, root.filePath("system-settings"));
    }
#ifndef Q_OS_WIN
    check(QSettings("StarProcessor", "App").fileName().startsWith(user + '/'),
          "Application preferences are not isolated");
#endif
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QCoreApplication::setOrganizationName("StarProcessor");
    QCoreApplication::setApplicationName("StarProcessor");
    QCoreApplication::setApplicationVersion(STARPROCESSOR_VERSION);
    // A fresh timestamp keeps automatic update checks out of these local tests.
    QSettings settings;
    settings.setValue("updates/lastCheckUtc", QDateTime::currentDateTimeUtc());
    settings.sync();
    check(settings.status() == QSettings::NoError, "Cannot isolate update check settings");
}

QDir prepareOutput(const QDir& root, const char* name) {
    const QDir output(root.filePath(QString::fromLatin1(name)));
    check(QDir().mkpath(output.absolutePath()), "Cannot create output fixture directory");
    QSettings settings("StarProcessor", "App");
    settings.clear();
    settings.setValue("outputPath", output.absolutePath());
    settings.setValue("outputFormat", "tiff16");
    settings.sync();
    check(settings.status() == QSettings::NoError, "Cannot prepare isolated preferences");
    return output;
}

QString translate(const char* text) {
    return QCoreApplication::translate("Nebulens", text);
}

QAction& menuAction(MainWindow& window, const QString& text) {
    for (auto* heading : window.menuBar()->actions()) {
        if (!heading->menu()) continue;
        for (auto* action : heading->menu()->actions()) {
            if (action->text() == text) return *action;
        }
    }
    throw std::runtime_error(QStringLiteral("Missing menu action: %1").arg(text).toStdString());
}

void choose(QComboBox& combo, const QVariant& data) {
    const int target = combo.findData(data);
    check(target >= 0 && combo.isVisible() && combo.isEnabled(), "Combo choice is not usable");
    combo.setFocus();
    while (combo.currentIndex() != target) {
        const int before = combo.currentIndex();
        QKeyEvent key(QEvent::KeyPress, before < target ? Qt::Key_Down : Qt::Key_Up,
                      Qt::NoModifier);
        QApplication::sendEvent(&combo, &key);
        check(combo.currentIndex() != before, "Combo box did not accept keyboard selection");
    }
}

bool drop(MainWindow& window, const QStringList& paths) {
    QMimeData mime;
    QList<QUrl> urls;
    for (const auto& path : paths) urls.append(QUrl::fromLocalFile(path));
    mime.setUrls(urls);
    QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent event(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &event);
    return event.isAccepted();
}

void selectSource(ProjectPanel& project, const QString& path) {
    for (auto* card : project.findChildren<FileCard*>()) {
        if (!card->isVisible() || !card->accessibleName().startsWith(QFileInfo(path).fileName())) continue;
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(6, 6),
                          card->mapToGlobal(QPoint(6, 6)), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(card, &press);
        check(project.currentFilePath() == path, "Filmstrip did not select the other source");
        return;
    }
    throw std::runtime_error("Source is missing from the visible filmstrip");
}

struct Workspace {
    MainWindow window;
    Toolbar& toolbar = child<Toolbar>(window);
    QComboBox& scenes = child<QComboBox>(toolbar, "toolbarSceneCombo");
    ProjectPanel& project = child<ProjectPanel>(window);
    PreviewPanel& preview = child<PreviewPanel>(window);
    ParamsPanel& params = child<ParamsPanel>(window);
    WorkflowRail& workflow = child<WorkflowRail>(window);
    QAction& start = menuAction(window, translate(u8"\u5f00\u59cb\u5904\u7406"));
    QAction& save = menuAction(window, translate(u8"\u5bfc\u51fa\u7ed3\u679c"));
    QAction& clear = menuAction(window, translate(u8"\u6e05\u7a7a\u9879\u76ee"));

    Workspace() {
        window.show();
        QApplication::processEvents();
    }

    void chooseScene(ProcessingScene scene) {
        choose(scenes, static_cast<int>(scene));
        check(project.currentScene() == scene, "The filmstrip did not adopt the scene");
    }
};

void checkNoRetiredEntrypoints(const Workspace& workspace) {
    check(!qobject_cast<QStackedWidget*>(workspace.window.centralWidget()),
          "Startup must not use a separate selector or a product page");
    const QRegularExpression retired(
        u8"print.?order|nebprint|receipt|advancedDarkroom|paperMasthead|\u51b2\u5370\u5355|\u56de\u6267",
        QRegularExpression::CaseInsensitiveOption);
    for (auto* widget : workspace.window.findChildren<QWidget*>()) {
        check(!retired.match(widget->objectName()).hasMatch() &&
                  !retired.match(QString::fromLatin1(widget->metaObject()->className())).hasMatch(),
              QStringLiteral("Retired widget remains in the window: %1").arg(widget->objectName()));
    }
    for (auto* action : workspace.window.findChildren<QAction*>()) {
        check(!retired.match(action->text()).hasMatch(),
              QStringLiteral("Retired menu action remains: %1").arg(action->text()));
    }
}

void testSceneWorkspace(const QDir& root) {
    const auto output = prepareOutput(root, "scene-output");
    const QStringList sources{root.filePath("first.dng"), root.filePath("second.dng")};
    {
        Workspace w;
        check(w.toolbar.isVisible() && w.scenes.isVisible() && w.workflow.isVisible() &&
                  w.project.isVisible() && w.preview.isVisible() && w.params.isVisible() &&
                  w.window.statusBar()->isVisible(), "The workbench must be visible on first show");
        check(w.scenes.count() == 6 && w.project.currentScene() == ProcessingScene::Nightscape &&
                  w.scenes.currentData().toInt() == static_cast<int>(ProcessingScene::Nightscape),
              "A fresh workspace must open at Nightscape with all six scenes in the toolbar");
        checkNoRetiredEntrypoints(w);
        check(!drop(w.window, {root.filePath("retired.nebprint")}) && w.project.filePaths().isEmpty(),
              "A retired document must not be accepted as a RAW source");
        check(!w.start.isEnabled() && !w.save.isEnabled(), "An empty workbench cannot process or export");
        check(drop(w.window, sources) && waitFor([&] { return !w.preview.currentImage().isNull(); }),
              "RAW drop should fill the filmstrip and decode the selected preview");
        const auto sourcePreview = w.preview.currentImage();
        const auto selected = w.project.currentFilePath();
        check(selected == sources.front() && w.start.isEnabled(), "Two RAWs should enable Nightscape");

        w.workflow.setCurrentStage(WorkflowStage::Alignment, true);
        auto& ref = child<QComboBox>(w.params, "referenceFrameCombo");
        choose(ref, sources.back());
        check(w.project.referenceFramePath() == sources.back(), "Inspector choice did not update the filmstrip reference");
        w.project.setReferenceFrame(sources.front());
        check(ref.currentData().toString() == sources.front(), "Filmstrip reference did not update the inspector");
        choose(ref, QString());
        check(w.project.referenceFramePath().isEmpty(), "Automatic choice did not clear the project reference");
        w.project.setReferenceFrame(sources.back());

        w.chooseScene(ProcessingScene::DeepSky);
        check(!w.start.isEnabled(), "Deep Sky must still require calibration inputs");
        w.chooseScene(ProcessingScene::Nightscape);
        check(w.project.filePaths() == sources && w.project.includedFilePaths() == sources &&
                  w.project.currentFilePath() == selected && w.preview.currentImage() == sourcePreview &&
                  w.project.referenceFramePath() == sources.back() && ref.currentData().toString() == sources.back() &&
                  w.start.isEnabled(), "Scene round-trip must retain the same originals, selection, reference and preview");
        w.chooseScene(ProcessingScene::DeepSky);
        w.clear.trigger();
        check(w.project.filePaths().isEmpty() && w.preview.currentImage().isNull() &&
                  w.project.referenceFramePath().isEmpty() && w.params.selectedReferenceFrame().isEmpty() &&
                  ref.count() == 1 && w.params.outputPath() == output.absolutePath(),
              "Clear must reset project sources and reference without changing output settings");
        check(w.window.close(), "Could not close the workspace");
    }
    {
        Workspace w;
        check(w.project.currentScene() == ProcessingScene::DeepSky &&
                  w.scenes.currentData().toInt() == static_cast<int>(ProcessingScene::DeepSky),
              "The next window must restore the most recently used scene");
        w.window.selectStartupScene(ProcessingScene::SingleFrame);
        w.window.importFiles({sources.front()});
        check(w.project.currentScene() == ProcessingScene::SingleFrame &&
                  w.scenes.currentData().toInt() == static_cast<int>(ProcessingScene::SingleFrame) &&
                  w.project.filePaths() == QStringList{sources.front()} && w.start.isEnabled(),
              "Explicit startup scene and RAW must override the persisted scene");
    }
}

void testOutputAndHistory(const QDir& root) {
    const QDir output = prepareOutput(root, "delivery-output");
    Workspace w;
    w.chooseScene(ProcessingScene::SingleFrame);
    check(drop(w.window, {root.filePath("first.dng")}), "Could not import a local RAW");
    w.start.trigger();
    check(!w.scenes.isEnabled() && !w.clear.isEnabled() && !w.save.isEnabled(),
          "Processing must lock scene, reset and export before starting the thread");
    auto& task = child<ProcessingWorker>(w.window);
    check(task.wait(30000), "RAW processing did not finish");
    check(task.errorString().isEmpty(), "RAW processing failed: " + task.errorString());
    const QString path = task.outputFile();
    check(QFileInfo(path).absolutePath() == output.absolutePath() && QFileInfo(path).size() > 0,
          "Processing must save the actual image in the requested directory");
    check(!w.scenes.isEnabled(), "The window must remain locked until the completion callback runs");
    check(waitFor([&] { return w.save.isEnabled() && w.preview.isShowingResult(); }),
          "The completed output must unlock the window and show the current image");

    w.window.loadStartupHistory(path);
    check(waitFor([&] { return w.preview.isShowingHistoryResult(); }) && !w.save.isEnabled(),
          "Historical output must load asynchronously as read-only");
    menuAction(w.window, translate(u8"\u8fd4\u56de\u5f53\u524d\u7ed3\u679c")).trigger();
    check(!w.preview.isShowingHistoryResult() && w.save.isEnabled(),
          "Returning to the current session must restore export eligibility");

    QString exportMessage;
    QTimer dismissDialog;
    QObject::connect(&dismissDialog, &QTimer::timeout, &w.window, [&] {
        if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            exportMessage = dialog->text();
            dialog->accept();
        }
    });
    dismissDialog.start(10);
    w.save.trigger();
    auto& encoder = child<ExportWorker>(w.window);
    check(encoder.wait(30000) && encoder.succeeded(), "Re-export failed");
    const QString exported = encoder.outputPath();
    check(waitFor([&] { return !exportMessage.isEmpty(); }) && exportMessage.contains(exported) &&
              QFileInfo(exported).size() > 0 && exported != path && QFileInfo::exists(path),
          "Re-export must report the actual saved path and preserve the previous file");
}

void testQueuedCompletion(const QDir& root) {
    const QDir output = prepareOutput(root, "queued-output");
    Workspace w;
    w.chooseScene(ProcessingScene::SingleFrame);
    const QStringList sources{root.filePath("first.dng"), root.filePath("second.dng")};
    check(drop(w.window, sources), "Could not drop the two sources");
    w.start.trigger();
    auto& task = child<ProcessingWorker>(w.window);
    // Joining does not dispatch the queued completion until the GUI loop runs again.
    check(task.wait(30000) && task.errorString().isEmpty(), "The full RAW job did not complete");
    const QString path = task.outputFile();
    check(QFileInfo(path).absolutePath() == output.absolutePath() &&
              QFileInfo(path).exists() && !w.clear.isEnabled() && !w.scenes.isEnabled(),
          "A published result must not unlock the project before its callback runs");
    w.clear.trigger();
    check(w.project.filePaths() == sources, "A queued completion must not let the project reset");
    selectSource(w.project, sources.back());
    check(waitFor([&] { return w.clear.isEnabled() && !w.preview.currentImage().isNull(); }) &&
              !w.preview.isShowingResult() && !w.save.isEnabled() && QFileInfo::exists(path),
          "An old completion must not replace the newly selected RAW or lose the saved file");
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setStyleSheet(StyleTokens::appStyleSheet());
    try {
        check(app.arguments().size() == 2, "Usage: WindowFlowTests.py <NebulensWindowTests>");
        const QDir root(app.arguments().at(1));
        check(QDir::fromNativeSeparators(qEnvironmentVariable("HOME")) == root.filePath("home"),
              "Run through WindowFlowTests.py to isolate the desktop settings");
#ifdef Q_OS_WIN
        TestRegistry registry;
        registry.install();
#endif
        configureSettings(root);
        AppLocalization::setPreferredLanguage(QString::fromLatin1(AppLocalization::kEnglish));
        AppLocalization::install(app);
        for (const auto& test : {
                 std::make_pair("Scene toolbar, RAW round-trip, reference and restart", testSceneWorkspace),
                 std::make_pair("Real output and asynchronous history", testOutputAndHistory),
                 std::make_pair("Queued completion does not publish stale preview", testQueuedCompletion),
             }) {
            test.second(root);
            std::cout << "PASS: " << test.first << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
