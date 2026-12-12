#include "IsolatedSettings.h"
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
#include <QSlider>
#include <QLabel>
#include <QPushButton>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <QUrl>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>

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

void configureSettings(const test::IsolatedSettings& isolatedSettings) {
    QCoreApplication::setOrganizationName("StarProcessor");
    QCoreApplication::setApplicationName("StarProcessor");
    QCoreApplication::setApplicationVersion(STARPROCESSOR_VERSION);
    // A fresh timestamp keeps automatic update checks out of these local tests.
    QSettings settings;
    isolatedSettings.verify(settings);
    settings.setValue("updates/lastCheckUtc", QDateTime::currentDateTimeUtc());
    settings.sync();
    check(settings.status() == QSettings::NoError, "Cannot isolate update check settings");
}

QDir prepareOutput(const QDir& root, const test::IsolatedSettings& isolatedSettings,
                   const char* name) {
    const QDir output(root.filePath(QString::fromLatin1(name)));
    check(QDir().mkpath(output.absolutePath()), "Cannot create output fixture directory");
    QSettings settings("StarProcessor", "App");
    isolatedSettings.verify(settings);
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
    QAction& start = menuAction(window, translate(u8"\u5904\u7406\u5e76\u4fdd\u5b58"));
    QAction& save = menuAction(window, translate(u8"\u53e6\u5b58\u4e00\u4efd"));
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

void testSceneWorkspace(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const auto output = prepareOutput(root, isolatedSettings, "scene-output");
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

void testExcludedSelection(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const QDir output = prepareOutput(root, isolatedSettings, "excluded-output");
    Workspace w;
    w.chooseScene(ProcessingScene::SingleFrame);
    const QStringList files{root.filePath("first.dng"), root.filePath("second.dng")};
    check(drop(w.window, files), "Drop both RAWs");
    selectSource(w.project, files.last());
    auto space = [&] {
        w.window.setFocus();
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(&w.window, &press);
    };
    space();
    check(w.project.currentFilePath() == files.last() &&
              w.project.includedFilePaths() == QStringList{files.first()} &&
              !w.start.isEnabled() && !w.save.isEnabled(),
          "Never substitute the first included photo for an excluded selection");
    w.start.trigger();
    check(!w.window.findChild<ProcessingWorker*>() && output.entryList(QDir::Files).isEmpty(),
          "Excluded selection must not create an output");
    space();
    check(w.start.isEnabled(), "Restoring the selected photo should allow processing");
    w.start.trigger();
    auto& worker = child<ProcessingWorker>(w.window);
    check(worker.wait(30000) && worker.errorString().isEmpty() &&
              worker.selectedReferenceFrame() == files.last() && QFileInfo::exists(worker.outputFile()),
          "Restoring a frame must process exactly that RAW");
    check(waitFor([&] {return w.save.isEnabled();}), "Successful single frame must unlock export");
}

void pressStage(Workspace& w, WorkflowStage stage) {
    const auto buttons = w.workflow.findChildren<QAbstractButton*>(QString(), Qt::FindDirectChildrenOnly);
    auto* button = buttons.at(static_cast<int>(stage));
    check(button->isVisible() && button->isEnabled(), "Requested inspector page must be available");
    button->click();
    QApplication::processEvents();
    check(w.workflow.currentStage() == stage, "Inspector navigation failed");
}

void testDraftAndPreset(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    prepareOutput(root, isolatedSettings, "draft-output");
    Workspace w;
    check(w.workflow.currentStage() == WorkflowStage::Assets, "Fresh project must start with the inputs");
    check(drop(w.window, {root.filePath("first.dng"),root.filePath("second.dng")}) &&
          waitFor([&]{return !w.preview.currentImage().isNull();}), "No source preview");
    pressStage(w, WorkflowStage::Stacking);
    auto& method = child<QComboBox>(w.params, "stackAlgorithm");
    auto& exposure = child<QSlider>(w.params, "exposureSlider");
    QKeyEvent next(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(&method, &next);
    check(w.params.stackMethod() == "average", "Select mean");
    pressStage(w, WorkflowStage::Adjustment);
    for (int i = 0; i < 10; ++i) {
        QKeyEvent increment(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QApplication::sendEvent(&exposure, &increment);
    }
    check(exposure.value()==10 && child<QLabel>(w.params,"adjustmentPreviewHint").isVisible(),
          "A camera preview must explain why adjustments are pending");
    auto& save = child<QPushButton>(w.params, "savePresetButton");
    QTimer dialogs;
    bool entered=false, confirmed=false;
    QObject::connect(&dialogs,&QTimer::timeout,[&]{
        if (auto* name = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            entered = true;
            name->setTextValue("Natural foreground");
            name->accept();
        } else if (auto* confirmation = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            confirmed = true;
            confirmation->accept();
        }
    });
    dialogs.start(15);
    save.click();
    dialogs.stop();
    check(entered && confirmed && w.params.stackMethod() == "average" && exposure.value()==10,
          "Saving a preset must not change the algorithm or exposure");
    w.chooseScene(ProcessingScene::StarTrail);
    check(exposure.value()==0, "A new scene must have its own first-visit defaults");
    w.chooseScene(ProcessingScene::Nightscape);
    check(w.workflow.currentStage()==WorkflowStage::Adjustment && exposure.value()==10 &&
          w.params.stackMethod()=="average","Scene round-trip must recover the adjustment page and draft");
    auto& presets = child<QComboBox>(w.params,"adjustmentPresets");
    QKeyEvent builtin(QEvent::KeyPress, Qt::Key_Home, Qt::NoModifier);
    QApplication::sendEvent(&presets,&builtin);
    QApplication::sendEvent(&presets,&next);
    check(w.params.stackMethod()=="median","Built-in should restore suggested method");
    QKeyEvent custom(QEvent::KeyPress, Qt::Key_End, Qt::NoModifier);
    QApplication::sendEvent(&presets,&custom);
    check(presets.currentText()=="Natural foreground" && w.params.stackMethod()=="average" && exposure.value()==10,
          "Explicit preset must win over automatic recommendation");
    w.chooseScene(ProcessingScene::SkyGround);
    pressStage(w,WorkflowStage::Adjustment);
    child<QPushButton>(w.params, "restoreDefaultsButton").click();
    check(w.params.skyGroundSeparationEnabled(),"Reset adjustment must not disable the scene");
}

void testZeroSkyPairs(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const QDir output = prepareOutput(root, isolatedSettings, "confirmation-output");
    Workspace w;
    w.chooseScene(ProcessingScene::Timelapse);
    check(drop(w.window, {root.filePath("ground-0.dng"), root.filePath("ground-1.dng"),
                          root.filePath("ground-2.dng")}), "Drop horizon fixtures");
    auto& report = child<QLabel>(w.params, "deliverySummary");
    auto& details = child<QPlainTextEdit>(w.params, "deliveryDetails");
    int prompts = 0;
    bool valid = true;
    QTimer answer;
    QObject::connect(&answer, &QTimer::timeout, [&] {
        auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!prompt) return;
        ++prompts;
        auto* cancel = prompt->button(QMessageBox::Cancel);
        valid &= cancel && prompt->defaultButton() == cancel &&
                 output.entryList(QDir::Dirs|QDir::NoDotAndDotDot).isEmpty();
        for (auto* button : prompt->buttons()) {
            if ((prompts == 1 && button == cancel) ||
                (prompts == 2 && prompt->buttonRole(button) == QMessageBox::AcceptRole)) {
                button->click();
                return;
            }
        }
        valid = false;
        prompt->reject();
    });
    answer.start(10);
    w.start.trigger();
    check(waitFor([&] {return prompts==1 && w.scenes.isEnabled();}) && valid && !w.save.isEnabled() &&
          output.entryList(QDir::Dirs|QDir::NoDotAndDotDot).isEmpty(), "Cancel must not publish a sequence");
    const QString incomplete = report.text();
    w.start.trigger();
    check(waitFor([&] {return prompts>=2 && w.preview.isShowingResult() && w.scenes.isEnabled();}) &&
          valid && prompts==2 && !w.save.isEnabled() && report.text()!=incomplete &&
          report.text().contains(translate(" · 仅地景降噪，天空未对齐")) &&
          details.toPlainText().contains("ground-2.dng"), "Ground-only delivery must be explicitly approved and reported");
    const auto dirs=output.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
    check(dirs.size()==1 && QDir(output.filePath(dirs.first())).entryList({"*.tiff"},QDir::Files).size()==3,
          "Explicit ground-only operation must write exactly three frames");
}

void testOutputAndHistory(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const QDir output = prepareOutput(root, isolatedSettings, "delivery-output");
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

    const auto currentImage = w.preview.currentImage();
    w.window.loadStartupHistory(path);
    check(waitFor([&] { return w.preview.isShowingHistoryResult(); }) && !w.save.isEnabled(),
          "Historical output must load asynchronously as read-only");
    check(currentImage.convertToFormat(QImage::Format_RGB888) ==
          w.preview.currentImage().convertToFormat(QImage::Format_RGB888),
          "Current and reopened TIFF must have matching display pixels");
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

void testCancelAndStaleDelivery(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const QDir output = prepareOutput(root, isolatedSettings, "cancel-output");
    Workspace w;
    const QString input = root.filePath("replacement.dng");
    check(QFile::copy(root.filePath("first.dng"), input), "Prepare a replaceable RAW");
    check(drop(w.window, {input, root.filePath("second.dng")}), "Import cancellation inputs");
    pressStage(w, WorkflowStage::Stacking);
    const auto toggle = [&] {
        QKeyEvent event(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
        QApplication::sendEvent(&w.window, &event);
    };
    toggle();
    check(!w.scenes.isEnabled() && w.start.isEnabled(), "Processing must keep the cancel shortcut active");
    toggle();
    check(waitFor([&]{return w.scenes.isEnabled();}) && !w.save.isEnabled() &&
              output.entryList(QDir::Files).isEmpty() &&
              child<QLabel>(w.params,"deliverySummary").text()==translate("本次处理已取消"),
          "Immediate keyboard cancellation must leave an explicit report and no output");
    w.chooseScene(ProcessingScene::SingleFrame);
    child<QAbstractButton>(w.toolbar,"projectProcessButton").click();
    check(waitFor([&]{return w.save.isEnabled();}), "Single frame did not publish after cancellation");
    const QImage result = w.preview.currentImage();
    w.chooseScene(ProcessingScene::StarTrail);
    check(!w.save.isEnabled() && !w.preview.isShowingResult(), "A different scene must not inherit the result");
    w.chooseScene(ProcessingScene::SingleFrame);
    check(w.preview.isShowingResult() && result == w.preview.currentImage() && w.save.isEnabled(),
          "Returning to the original scene should recover its exact active result");
    QFile source(input);
    check(source.open(QIODevice::ReadWrite) &&
              source.setFileTime(QDateTime::currentDateTimeUtc().addSecs(120), QFileDevice::FileModificationTime),
          "Update timestamp of the test-only source");
    source.close();
    QTimer::singleShot(0, &w.window, [] {
        if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) dialog->accept();
    });
    w.save.trigger();
    check(!w.save.isEnabled() && !w.window.findChild<ExportWorker*>() &&
              output.entryList(QDir::Files).size()==1, "Same-path replacements must not re-export stale pixels");
}

void testQueuedCompletion(const QDir& root, const test::IsolatedSettings& isolatedSettings) {
    const QDir output = prepareOutput(root, isolatedSettings, "queued-output");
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
        const test::IsolatedSettings isolatedSettings;
        configureSettings(isolatedSettings);
        AppLocalization::setPreferredLanguage(QString::fromLatin1(AppLocalization::kEnglish));
        AppLocalization::install(app);
        for (const auto& test : {
                 std::make_pair("Scene toolbar, RAW round-trip, reference and restart", testSceneWorkspace),
                 std::make_pair("No implicit source substitution", testExcludedSelection),
                 std::make_pair("Scene drafts and preset selection", testDraftAndPreset),
                 std::make_pair("No implicit ground-only processing", testZeroSkyPairs),
                 std::make_pair("Real output and asynchronous history", testOutputAndHistory),
                 std::make_pair("Cancel shortcut and same-path replacement", testCancelAndStaleDelivery),
                 std::make_pair("Queued completion does not publish stale preview", testQueuedCompletion),
             }) {
            test.second(root, isolatedSettings);
            std::cout << "PASS: " << test.first << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
