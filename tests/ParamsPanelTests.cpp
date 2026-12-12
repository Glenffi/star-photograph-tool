#include "IsolatedSettings.h"
#include "ui/ParamsPanel.h"
#include "ui/StyleTokens.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QLabel>
#include <QGroupBox>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdlib>
#include <iostream>

namespace {

void check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

template <typename T>
T* control(ParamsPanel& panel, const char* name) {
    auto* widget = panel.findChild<T*>(QString::fromLatin1(name));
    check(widget, name);
    return widget;
}

QString fixtureFile(const QTemporaryDir& directory, const QString& name) {
    QFile file(directory.filePath(name));
    check(file.open(QIODevice::WriteOnly), "Fixture should be writable");
    return QFileInfo(file).canonicalFilePath();
}

void chooseFiles(QPushButton* button, const QStringList& paths) {
    check(button->isVisible() && button->isEnabled(), "Import action should be usable");
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, [&paths]() {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        check(dialog, "Pressing an import button should open the file chooser");
        if (paths.isEmpty()) {
            dialog->reject();
            return;
        }
        if (paths.size() == 1) {
            dialog->selectFile(paths.first());
        } else {
            auto* fileName = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
            check(fileName, "The file chooser should provide a filename field");
            fileName->setText(QLatin1Char('"') + paths.join(QStringLiteral("\" \"")) +
                              QLatin1Char('"'));
        }
        static_cast<QDialog*>(dialog)->accept();
        check(dialog->result() == QDialog::Accepted, "Fixture selection should be accepted");
    });
    timer.start(0);
    button->click();
    check(!timer.isActive(), "Import action should run the file chooser");
}

void pressKey(QWidget* widget, Qt::Key key) {
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}

void checkReferenceSelection(ParamsPanel& panel) {
    panel.showWorkflowStage(WorkflowStage::Alignment);
    auto* combo = control<QComboBox>(panel, "referenceFrameCombo");
    const QString light = QStringLiteral("/tmp/group-one/light.dng");
    const QString second = QStringLiteral("/tmp/group-two/light.dng");
    QStringList choices;
    QStringList events;
    const auto choiceConnection = QObject::connect(
        &panel, &ParamsPanel::referenceChoiceChanged, &panel,
        [&](const QString& path) {
            choices.append(path);
            events.append(QStringLiteral("choice"));
        });
    const auto paramsConnection = QObject::connect(
        &panel, &ParamsPanel::paramsChanged, &panel, [&] {
            events.append(QStringLiteral("params"));
        });

    panel.updateRefFrameList({light});
    panel.setSelectedReferenceFrame(light);
    panel.updateRefFrameList({second, light});
    check(panel.selectedReferenceFrame() == light && combo->currentIndex() == 2 &&
              events.isEmpty(),
          "Refreshing identical basenames should preserve the reference by full path");
    panel.setSelectedReferenceFrame({});
    check(panel.selectedReferenceFrame().isEmpty() && combo->currentIndex() == 0 &&
              events.isEmpty(),
          "Mirroring automatic reference must unpin the frame without a user signal");

    pressKey(combo, Qt::Key_Down);
    check(choices == QStringList{second} && panel.selectedReferenceFrame() == second &&
              events == QStringList{QStringLiteral("choice"), QStringLiteral("params")},
          "User selection should publish its full path before notifying parameter listeners");
    pressKey(combo, Qt::Key_Up);
    pressKey(combo, Qt::Key_Up);
    check(choices == QStringList{second, QString()} && events.size() == 4 &&
              panel.selectedReferenceFrame().isEmpty(),
          "Selecting automatic should notify once with an empty path");
    panel.setSelectedReferenceFrame(light);
    panel.updateRefFrameList({second});
    check(events.size() == 4 && panel.selectedReferenceFrame().isEmpty() &&
              combo->currentIndex() == 0,
          "Removing the pinned candidate should fall back to automatic silently");
    QObject::disconnect(paramsConnection);
    QObject::disconnect(choiceConnection);
}

void checkCalibrationAndProjectClear(ParamsPanel& panel, const QTemporaryDir& directory) {
    panel.applySceneProfile(ProcessingScene::DeepSky, false);
    panel.showCalibrationSettings();
    QApplication::processEvents();
    auto* group = control<QGroupBox>(panel, "calibrationGroup");
    auto* status = control<QLabel>(panel, "calibrationStatus");
    auto* saveMasters = control<QCheckBox>(panel, "saveGeneratedMasters");
    const QString initialStatus = status->text();
    check(group->isVisible() && status->property("status").toString() == "waiting" &&
              !saveMasters->isVisible(),
          "Empty DeepSky calibration should show its needs and no Master save action");

    auto* darkRaw = control<QPushButton>(panel, "calibrationDarkRaw");
    auto* darkMasterButton = control<QPushButton>(panel, "calibrationDarkMaster");
    auto* darkClear = control<QPushButton>(panel, "calibrationDarkClear");
    auto* flatRaw = control<QPushButton>(panel, "calibrationFlatRaw");
    auto* flatMasterButton = control<QPushButton>(panel, "calibrationFlatMaster");
    auto* flatClear = control<QPushButton>(panel, "calibrationFlatClear");
    auto* biasRaw = control<QPushButton>(panel, "calibrationBiasRaw");
    auto* biasClear = control<QPushButton>(panel, "calibrationBiasClear");
    auto* darkFlatRaw = control<QPushButton>(panel, "calibrationDarkFlatRaw");
    auto* darkFlatClear = control<QPushButton>(panel, "calibrationDarkFlatClear");
    for (auto* button : {darkClear, flatClear, biasClear, darkFlatClear}) {
        check(button->isVisible() && !button->isEnabled() &&
                  button->mapTo(&panel, button->rect().topRight()).x() < panel.width(),
              "Each legacy calibration row should have room for its clear button");
    }
    check(biasRaw->isVisible() && biasRaw->isEnabled() &&
              darkFlatRaw->isVisible() && darkFlatRaw->isEnabled(),
          "Bias and Dark Flat must be available to import before Flat is chosen");

    const auto rawGroup = [&directory](const QString& role) {
        QStringList paths;
        for (int i = 1; i <= 3; ++i) {
            paths.append(fixtureFile(directory, QStringLiteral("%1-%2.dng").arg(role).arg(i)));
        }
        return paths;
    };
    const QStringList darks = rawGroup(QStringLiteral("dark"));
    const QStringList flats = rawGroup(QStringLiteral("flat"));
    const QStringList biases = rawGroup(QStringLiteral("bias"));
    const QStringList darkFlats = rawGroup(QStringLiteral("dark-flat"));
    const QString darkMaster = fixtureFile(directory, QStringLiteral("dark.spmaster"));
    const QString flatMaster = fixtureFile(directory, QStringLiteral("flat.spmaster"));
    const QString biasMaster = fixtureFile(directory, QStringLiteral("bias.spmaster"));

    chooseFiles(darkRaw, darks.mid(0, 1));
    chooseFiles(darkRaw, {});
    check(panel.darkFramePaths() == darks.mid(0, 1) &&
              status->text().contains(QString::fromUtf8("2 张 RAW")),
          "Canceling the chooser should keep the current RAW group and missing count");
    chooseFiles(darkRaw, darks);
    check(panel.darkFramePaths().size() == 3,
          "Adding RAWs must extend the group without adding the same file twice");
    chooseFiles(flatRaw, flats);
    check(!panel.deepSkyCalibrationInputsComplete() &&
              status->text().contains(QString::fromUtf8("同曝光")),
          "RAW Flat should require either Bias or an exposure-matched Dark Flat");
    chooseFiles(biasRaw, biases);
    check(panel.biasFramePaths().size() == 3 && panel.deepSkyCalibrationInputsComplete(),
          "RAW Bias should make the imported RAW groups ready");
    chooseFiles(darkFlatRaw, darkFlats);
    check(panel.darkFlatFramePaths().size() == 3 && !panel.deepSkyCalibrationInputsComplete() &&
              status->text().contains(QString::fromUtf8("移除一组")),
          "For RAW Dark, using two Flat offsets should be reported as a conflict");
    biasClear->click();
    check(panel.biasFramePaths().isEmpty() && panel.deepSkyCalibrationInputsComplete(),
          "Clearing Bias should allow Dark Flat to supply the RAW Flat offset");

    chooseFiles(control<QPushButton>(panel, "calibrationBiasMaster"), {biasMaster});
    chooseFiles(darkMasterButton, {darkMaster});
    check(panel.darkFramePaths().isEmpty() && panel.masterDarkPath() == darkMaster &&
              panel.masterBiasPath() == biasMaster && panel.deepSkyCalibrationInputsComplete(),
          "Master Dark replaces RAW Dark and defers the Bias rule to metadata preflight");
    chooseFiles(flatMasterButton, {flatMaster});
    check(panel.flatFramePaths().isEmpty() && panel.masterFlatPath() == flatMaster &&
              !panel.deepSkyCalibrationInputsComplete() && darkFlatClear->isEnabled(),
          "Importing Master Flat must leave an incompatible Dark Flat clearable");
    darkFlatClear->click();
    check(panel.darkFlatFramePaths().isEmpty() && panel.deepSkyCalibrationInputsComplete(),
          "Clearing the unused Dark Flat should make the Masters ready");
    darkClear->click();
    check(panel.masterDarkPath().isEmpty() && !panel.deepSkyCalibrationInputsComplete(),
          "Clearing Dark must remove an imported Master as well as RAW sources");
    chooseFiles(darkMasterButton, {darkMaster});
    flatClear->click();
    check(panel.masterFlatPath().isEmpty() && !panel.deepSkyCalibrationInputsComplete(),
          "Clearing Flat must remove an imported Master");
    chooseFiles(flatMasterButton, {flatMaster});
    chooseFiles(flatRaw, flats);
    check(panel.masterFlatPath().isEmpty() && panel.flatFramePaths().size() == 3,
          "Switching back to RAW Flat should replace the previous Master");
    chooseFiles(darkFlatRaw, darkFlats);

    saveMasters->click();
    group->setChecked(false);
    check(!saveMasters->isVisible() && panel.saveGeneratedMasters(),
          "Collapsing calibration must not change whether Masters will be saved");
    panel.showCalibrationSettings();
    check(group->isChecked() && saveMasters->isVisible() && saveMasters->isChecked(),
          "The calibration shortcut should reopen the configured section");

    panel.showWorkflowStage(WorkflowStage::Stacking);
    check(!panel.skyGroundSeparationEnabled() && !control<QComboBox>(panel, "skyGroundModeCombo")->isVisible(),
          "Deep Sky cannot offer a mask that the calibration pipeline would ignore");
    auto* method = control<QComboBox>(panel, "stackAlgorithm");
    auto* kappa = control<QSlider>(panel, "stackKappa");
    check(method->currentText() == "Winsorized" && kappa->isEnabled(),
          "Winsorization requires an editable MAD threshold");
    pressKey(method, Qt::Key_Home);
    check(!kappa->isEnabled(), "Median has no kappa threshold");
    pressKey(method, Qt::Key_End);
    check(kappa->isEnabled(), "Changing back to Winsorized must enable kappa");
    panel.applySceneProfile(ProcessingScene::Nightscape, false);
    panel.showWorkflowStage(WorkflowStage::Stacking);
    control<QComboBox>(panel, "skyGroundModeCombo")->setCurrentIndex(1);
    chooseFiles(control<QPushButton>(panel, "importMaskButton"),
                {fixtureFile(directory, QStringLiteral("project-mask.png"))});
    panel.setModifiedCameraGrayPoint(0.2, 0.8);
    const QString light = QStringLiteral("/tmp/selected-light.dng");
    panel.updateRefFrameList({light});
    panel.setSelectedReferenceFrame(light);
    panel.setProcessingReport(QStringLiteral("Old project report"));
    check(!panel.userMaskPath().isEmpty() && panel.hasModifiedCameraGrayPoint() &&
              panel.skyGroundMode() == SkyGroundMask::UserMask,
          "Clear fixture should hold a mask and manual gray point");

    const QString signature = panel.processingSignature();
    const QString output = directory.filePath(QStringLiteral("output"));
    control<QComboBox>(panel, "outputFormatCombo")->setCurrentIndex(1);
    panel.setOutputPath(output);
    check(panel.outputFormat() == QStringLiteral("png8") &&
              panel.processingSignature() == signature,
          "Output settings must not change the pixel signature");

    int changes = 0;
    int referenceChanges = 0;
    const auto paramsConnection = QObject::connect(
        &panel, &ParamsPanel::paramsChanged, &panel, [&] { ++changes; });
    const auto referenceConnection = QObject::connect(
        &panel, &ParamsPanel::referenceChoiceChanged, &panel, [&] { ++referenceChanges; });
    panel.clearProjectSources();
    check(changes == 1 && referenceChanges == 0 && panel.skyGroundSeparationEnabled(),
          "Clear should publish a single change and preserve the enabled separation option");
    panel.applySceneProfile(ProcessingScene::DeepSky, false);
    panel.showCalibrationSettings();
    check(changes == 2 && referenceChanges == 0 && status->text() == initialStatus &&
              !panel.deepSkyCalibrationInputsComplete() &&
              !saveMasters->isChecked() && !saveMasters->isVisible() &&
              !darkClear->isEnabled(),
          "Clearing project sources should publish one completed calibration reset");
    check(panel.darkFramePaths().isEmpty() && panel.flatFramePaths().isEmpty() &&
              panel.biasFramePaths().isEmpty() && panel.darkFlatFramePaths().isEmpty() &&
              panel.masterDarkPath().isEmpty() && panel.masterFlatPath().isEmpty() &&
              panel.masterBiasPath().isEmpty() && panel.masterDarkFlatPath().isEmpty(),
          "Project clear must remove all calibration RAW and Master sources");
    check(panel.userMaskPath().isEmpty() && panel.skyGroundMode() == SkyGroundMask::AutoDetect &&
              !panel.hasModifiedCameraGrayPoint() && panel.selectedReferenceFrame().isEmpty() &&
              control<QComboBox>(panel, "referenceFrameCombo")->count() == 1,
          "Project clear must remove the project's mask, gray point, and reference choices");
    check(!panel.skyGroundSeparationEnabled() && panel.modifiedCameraColorEnabled() &&
              panel.noiseReductionStrength() == 47 &&
              panel.basicAdjustmentOptions().exposureTenths == 13 &&
              panel.outputFormat() == QStringLiteral("png8") && panel.outputPath() == output,
          "Project clear must preserve general adjustments and output preferences");

    chooseFiles(darkRaw, darks);
    check(saveMasters->isVisible() && !saveMasters->isChecked() &&
              saveMasters->property("thumbPosition").toReal() == 0.0,
          "Reimporting RAWs after clearing must show the Master save toggle in its off state");

    panel.updateRefFrameList({light});
    panel.setSelectedReferenceFrame(light);
    panel.showWorkflowStage(WorkflowStage::Adjustment);
    control<QPushButton>(panel, "restoreDefaultsButton")->click();
    check(panel.darkFramePaths() == darks && panel.outputFormat() == QStringLiteral("png8") &&
              panel.outputPath() == output && panel.basicAdjustmentOptions().isNeutral(),
          "Resetting adjustments must preserve calibration selections and delivery settings");
    check(panel.selectedReferenceFrame() == light && changes == 4 && referenceChanges == 0,
          "Resetting parameter defaults must not leave the project with a different reference");
    QObject::disconnect(paramsConnection);
    QObject::disconnect(referenceConnection);
}

} // namespace

int main(int argc, char* argv[]) try {
    QApplication app(argc, argv);
    QLocale::setDefault(QLocale(QLocale::English));
    app.setStyleSheet(StyleTokens::appStyleSheet());
    QTemporaryDir settingsDirectory;
    check(settingsDirectory.isValid(),
          "Temporary settings directory should be available");
    // Release the temporary settings even when a widget assertion calls std::exit.
    static const test::IsolatedSettings isolatedSettings;

    {
        QSettings settings("StarProcessor", "App");
        isolatedSettings.verify(settings);
        settings.clear();
        settings.setValue("stackMethod", 3);
        settings.setValue("noiseReductionEnabled", true);
        settings.setValue("noiseReductionStrength", 47);
        settings.setValue("skyGroundSepEnabled", true);
        settings.setValue("exposureTenths", 13);
        settings.setValue("starReduceEnabled", true);
        settings.setValue("starReduceStrength", 63);
        settings.setValue("outputPath",
                          QDir::homePath() + "/StarProcessor/Output");
        settings.sync();
        check(settings.status() == QSettings::NoError, "Cannot write isolated preferences");
    }

    ParamsPanel panel;
    panel.resize(StyleTokens::Layout::kRightPanelMinimumWidth, 680);
    panel.show();
    check(panel.stackMethod() == QStringLiteral("winsorized") &&
              panel.noiseReductionEnabled() &&
              panel.noiseReductionStrength() == 47 &&
              panel.basicAdjustmentOptions().exposureTenths == 13 &&
              panel.starReduceEnabled() &&
              panel.starReduceStrength() == 63 &&
              panel.outputPath() == QDir::homePath() + "/Nebulens/Output",
          "ParamsPanel should load persisted processing settings");

    panel.applySceneProfile(ProcessingScene::Nightscape, false);
    check(panel.stackMethod() == QStringLiteral("winsorized") &&
              panel.noiseReductionStrength() == 47 &&
              panel.basicAdjustmentOptions().exposureTenths == 13 &&
              panel.starReduceStrength() == 63,
          "Startup scene visibility must not overwrite persisted settings");

    panel.recommendStackMethod(10);
    check(panel.stackMethod() == QStringLiteral("winsorized"),
          "Automatic recommendation must preserve a restored user choice");

    panel.showWorkflowStage(WorkflowStage::Output);
    auto* inspectorTitle = panel.findChild<QLabel*>(
        QStringLiteral("inspectorTitle"));
    check(inspectorTitle &&
              inspectorTitle->text() == QString::fromUtf8("输出与历史"),
          "Workflow stage selection should update the stage inspector");

    panel.showWorkflowStage(WorkflowStage::Adjustment);
    QGroupBox* basicGroup = nullptr;
    for (QGroupBox* group : panel.findChildren<QGroupBox*>()) {
        if (group->title() == QString::fromUtf8("基础调色")) {
            basicGroup = group;
            break;
        }
    }
    check(basicGroup && basicGroup->isCheckable(),
          "Inspector sections should be genuinely collapsible");
    basicGroup->setChecked(false);
    QApplication::processEvents();
    check(basicGroup->minimumHeight() == 34,
          "Collapsed inspector sections should keep only their heading");

    QGroupBox* optimizeGroup = nullptr;
    for (QGroupBox* group : panel.findChildren<QGroupBox*>()) {
        if (group->title() == QString::fromUtf8("降噪与增强")) {
            optimizeGroup = group;
            break;
        }
    }
    QSlider* disabledDependentSlider = nullptr;
    if (optimizeGroup) {
        for (QSlider* slider : optimizeGroup->findChildren<QSlider*>()) {
            if (!slider->isEnabled()) {
                disabledDependentSlider = slider;
                break;
            }
        }
    }
    check(disabledDependentSlider,
          "Adjustment fixture should contain a disabled dependent slider");
    optimizeGroup->setChecked(false);
    optimizeGroup->setChecked(true);
    QApplication::processEvents();
    check(!disabledDependentSlider->isEnabled(),
          "Collapsing a section must preserve dependent control state");

    checkReferenceSelection(panel);
    checkCalibrationAndProjectClear(panel, settingsDirectory);
    {
        QSettings settings("StarProcessor", "App");
        isolatedSettings.verify(settings);
        settings.setValue("outputPath",
                          QDir::homePath() + QString::fromUtf8("/星炼/Output"));
        settings.sync();
        check(settings.status() == QSettings::NoError, "Cannot write isolated preferences");
    }
    ParamsPanel previousBrandPanel;
    check(previousBrandPanel.outputPath() ==
              QDir::homePath() + "/Nebulens/Output",
          "Previous display-brand output path should migrate to Nebulens");

    std::cout << "Params panel tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
