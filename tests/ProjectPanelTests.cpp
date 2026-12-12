#include "core/ThumbnailGenerator.h"
#include "ui/ProjectPanel.h"
#include "ui/StyleTokens.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QString>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <cstdlib>
#include <iostream>

namespace {

void check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

void checkAutomaticImport() {
    ProjectPanel panel;
    QTemporaryDir directory;
    check(directory.isValid(), "Drag/drop fixture must have its own directory");
    const auto document = QUrl::fromLocalFile(directory.filePath("archived.nebprint"));
    const QString light = directory.filePath("Camera_0001.DnG");
    QMimeData mime;
    mime.setUrls({document});
    QDragEnterEvent documentDrag({}, Qt::CopyAction, &mime, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&panel, &documentDrag);
    check(!documentDrag.isAccepted() && panel.totalFileCount() == 0,
          "An archived document must not be queued as a camera exposure");

    mime.setUrls({document, QUrl(QStringLiteral("https://example.invalid/remote.dng")),
                  QUrl::fromLocalFile(light)});
    QDragEnterEvent mixedDrag({}, Qt::CopyAction, &mime, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&panel, &mixedDrag);
    QDropEvent drop({}, Qt::CopyAction, &mime, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&panel, &drop);
    check(mixedDrag.isAccepted() && drop.isAccepted() && panel.filePaths() == QStringList{light},
          "A mixed drop must keep only the local camera image");
}

void checkSourceSignature() {
    QTemporaryDir directory;
    check(directory.isValid(), "Source signature fixture needs a writable directory");
    const QString path = directory.filePath(QStringLiteral("light.dng"));
    const auto modify = [&path](const QByteArray& content, const QDateTime& time) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                  file.write(content) == content.size() && file.flush() &&
                  file.setFileTime(time, QFileDevice::FileModificationTime),
              "Source signature fixture must support setting size and mtime");
    };
    const QDateTime firstTime = QDateTime::fromMSecsSinceEpoch(1500000000000LL);
    const QDateTime secondTime = firstTime.addSecs(10);
    modify("a", firstTime);
    ProjectPanel panel;
    panel.addFiles({path});
    const QString first = panel.processingSourceSignature();
    modify("b", secondTime);
    const QString modified = panel.processingSourceSignature();
    check(modified != first, "Same-path replacements with a new mtime should invalidate results");
    modify("bb", secondTime);
    check(panel.processingSourceSignature() != modified,
          "Same-path replacements with a new size should invalidate results");
    panel.toggleSelectedExclusion();
    const QString excluded = panel.processingSourceSignature();
    modify("changed again", secondTime.addSecs(10));
    check(panel.processingSourceSignature() == excluded,
          "Changing an excluded file should not invalidate results");
}

void checkThumbnailQueue() {
    QTemporaryDir directory;
    check(directory.isValid(), "Thumbnail fixture needs a writable directory");
    const QString previewPath = directory.filePath(QStringLiteral("first.dng"));
    QStringList others{
        directory.filePath(QStringLiteral("second.dng")),
        directory.filePath(QStringLiteral("third.dng"))};
    ProjectPanel panel;
    auto* thumbnails = panel.findChild<ThumbnailGenerator*>();
    check(thumbnails, "The filmstrip needs its thumbnail generator");
    QStringList generated;
    QEventLoop pending;
    QObject::connect(thumbnails, &ThumbnailGenerator::thumbnailReady, &pending,
                     [&](const QString& path, const QPixmap&) {
                         generated.append(path);
                         if (generated.size() >= others.size()) pending.quit();
                     });
    QObject::connect(&panel, &ProjectPanel::fileSelected, &panel, [&](const QString& path) {
        check(path == previewPath, "Import should request the first source preview");
        QImage preview(8, 8, QImage::Format_RGB32);
        preview.fill(Qt::red);
        panel.applyPreviewData(path, preview, 100, 1.0, 2.8, 24);
    });
    panel.addFiles(QStringList{previewPath} + others);
    QTimer::singleShot(3000, &pending, &QEventLoop::quit);
    pending.exec();
    generated.sort();
    others.sort();
    check(generated == others && panel.currentFilePath() == previewPath,
          "Synchronous preview should release only the other thumbnails without switching selection");
}

FileCard* visibleCard(ProjectPanel& panel, const QString& path) {
    QApplication::processEvents();  // Layouts show newly inserted cards on the event loop.
    const QString fileName = QFileInfo(path).fileName();
    for (auto* card : panel.findChildren<FileCard*>()) {
        auto* label = card->findChild<QLabel*>(QStringLiteral("filmstripFileName"));
        if (card->isVisible() && label && label->toolTip() == fileName) return card;
    }
    check(false, "The expected source card should be visible");
    return nullptr;
}

void click(QWidget* widget, const QPoint& position) {
    const QPoint global = widget->mapToGlobal(position);
    QMouseEvent press(QEvent::MouseButtonPress, position, global,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, position, global,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &release);
}

void useContextAction(ProjectPanel& panel, FileCard* card, const QString& text) {
    auto* menu = panel.findChild<QMenu*>();
    check(menu, "The filmstrip should provide a context menu");
    QTimer::singleShot(0, menu, [menu, text] {
        for (QAction* action : menu->actions()) {
            if (action->text() == text) {
                check(action->isEnabled(), "The context action should be enabled");
                click(menu, menu->actionGeometry(action).center());
                menu->close();
                return;
            }
        }
        check(false, "The context menu should provide the requested action");
    });
    const QPoint position = card->rect().center();
    QContextMenuEvent context(QContextMenuEvent::Mouse, position, card->mapToGlobal(position));
    QApplication::sendEvent(card, &context);
}

void checkFilmstripPresentation() {
    QTemporaryDir directory;
    check(directory.isValid(), "Filmstrip presentation fixture needs a writable directory");
    const QString first = directory.filePath("Milky_Way_Outpost_East_0000841.ARW");
    const QString second = directory.filePath("Milky_Way_Outpost_East_0000842.ARW");
    ProjectPanel panel;
    panel.resize(350, StyleTokens::Layout::kFilmstripHeight);
    panel.show();
    panel.addFiles({first, second});
    QImage preview(120, 80, QImage::Format_RGB32);
    preview.fill(QColor(184, 141, 104));
    panel.applyPreviewData(first, preview, 6400, 20, 2.8, 24);

    auto* firstCard = visibleCard(panel, first);
    auto* secondCard = visibleCard(panel, second);
    auto* name = firstCard->findChild<QLabel*>(QStringLiteral("filmstripFileName"));
    auto* firstStatus = firstCard->findChild<QLabel*>(QStringLiteral("filmstripStatus"));
    auto* secondStatus = secondCard->findChild<QLabel*>(QStringLiteral("filmstripStatus"));
    check(name && firstStatus && secondStatus && name->font().pixelSize() >= 11 &&
              name->text().endsWith(QStringLiteral("0000841.ARW")) &&
              name->text().startsWith(QChar(0x2026)),
          "A long filename should keep its sequence number at readable type size");

    int edits = 0;
    QObject::connect(&panel, &ProjectPanel::filesChanged, &panel, [&] { ++edits; });
    QObject::connect(&panel, &ProjectPanel::referenceFrameChanged, &panel, [&] { ++edits; });
    const QString initialSignature = panel.processingSourceSignature();
    panel.setEditingEnabled(false);
    panel.setAutomaticReference(second);
    check(edits == 0 && panel.referenceFramePath().isEmpty() &&
              panel.processingSourceSignature() == initialSignature &&
              panel.currentFilePath() == first && firstStatus->isHidden() &&
              secondStatus->isVisible() && secondStatus->text() == QStringLiteral("自动参考") &&
              !secondCard->property("selected").toBool(),
          "The automatic reference is a display marker independent of selection and processing inputs");
    panel.setEditingEnabled(true);

    const auto render = [](FileCard* card) {
        return card->grab().toImage().scaled(card->size());
    };
    const QImage before = render(firstCard);
    const QPoint edge(1, firstCard->height() / 2);
    const QPoint photo(firstCard->width() / 2, firstCard->height() / 2);
    const QPoint filenameBand = name->geometry().topLeft() + QPoint(3, 3);
    check(before.pixelColor(edge).red() > 180 &&
              render(secondCard).pixelColor(edge).red() < 90 &&
              before.pixelColor(photo) == QColor(184, 141, 104) &&
              before.pixelColor(filenameBand).red() < 60,
          "The photo must leave room for the gold selection edge and an independent dark filename band");

    useContextAction(panel, firstCard, QStringLiteral("排除此帧"));
    const QImage after = render(firstCard);
    check(panel.currentFilePath() == first && panel.filePaths() == QStringList{second} &&
              secondStatus->isHidden() &&
              firstStatus->isVisible() && firstStatus->text() == QStringLiteral("已排除") &&
              firstStatus->font().pixelSize() >= 11 &&
              after.pixelColor(edge) == before.pixelColor(edge) &&
              after.pixelColor(filenameBand) == before.pixelColor(filenameBand) &&
              after.pixelColor(photo).red() > 140 && after.pixelColor(photo).red() < 184,
          "Exclusion should keep the outline and filename visible while gently dimming the photo");
    panel.setAutomaticReference(first);
    check(!firstCard->property("automaticReference").toBool(),
          "An excluded source cannot be shown as the automatic reference");
    panel.setAutomaticReference(second);
    click(secondCard, secondCard->rect().center());
    check(panel.currentFilePath() == second && secondStatus->isHidden() &&
              secondCard->accessibleName().contains(QStringLiteral("正在查看")),
          "Selecting another card should clear the transient reference and expose current viewing");

    panel.setAutomaticReference(second);
    useContextAction(panel, firstCard, QStringLiteral("设为参考帧"));
    check(panel.referenceFramePath() == first && firstStatus->text() == QStringLiteral("手选参考") &&
              secondStatus->isHidden() && panel.currentFilePath() == second,
          "Pinning a frame should explicitly distinguish the manual reference from current viewing");
}

void checkLongSequenceBrowsing() {
    QTemporaryDir directory;
    check(directory.isValid(), "The long sequence fixture needs a writable directory");
    QStringList paths;
    for (int i = 1; i <= 1200; ++i) {
        paths.append(directory.filePath(QStringLiteral("Sequence_2026_DSC_%1.ARW")
                                           .arg(i, 5, 10, QLatin1Char('0'))));
    }
    ProjectPanel panel;
    panel.resize(430, StyleTokens::Layout::kFilmstripHeight);
    panel.show();
    panel.activateWindow();
    panel.addFiles(paths + QStringList{paths.at(12), paths.last()});
    check(panel.filePaths() == paths && panel.currentFilePath() == paths.first(),
          "A long sequence should keep source order and reject duplicate paths");

    auto* area = panel.findChild<QScrollArea*>(QStringLiteral("filmstripScroll"));
    auto* last = visibleCard(panel, paths.last());
    auto* scroll = area->horizontalScrollBar();
    check(scroll->maximum() > 0, "A long sequence should have horizontal overflow");
    scroll->setValue(scroll->maximum());
    const QRect lastRect(last->mapTo(area->viewport(), QPoint()), last->size());
    check(area->viewport()->rect().contains(lastRect),
          "The scrollbar must leave enough height for the entire last card");
    click(last, last->rect().center());
    last->setFocus(Qt::TabFocusReason);
    check(panel.currentFilePath() == paths.last() && last->hasFocus(),
          "The last source should be selectable and focusable at the end of the strip");
    const QString penultimate = paths.at(paths.size() - 2);
    auto* preceding = visibleCard(panel, penultimate);
    QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
    QApplication::sendEvent(last, &left);
    check(panel.currentFilePath() == penultimate && preceding->hasFocus(),
          "Left arrow should select the previous frame and move keyboard focus to it");
    panel.removeSelected();
    check(panel.currentFilePath() == paths.last() && panel.undoLastRemoval() &&
              panel.currentFilePath() == penultimate && panel.filePaths() == paths,
          "Removal and undo should keep the shifted path lookup and selection in sync");
    auto* restored = visibleCard(panel, penultimate);
    check(area->viewport()->rect().contains(
              QRect(restored->mapTo(area->viewport(), QPoint()), restored->size())),
          "Undo should scroll the restored selection into view");
    panel.clearFiles();
    panel.addFiles({paths.last()});
    check(panel.filePaths() == QStringList{paths.last()},
          "Clearing the strip should allow a source to be reimported");
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setStyleSheet(StyleTokens::appStyleSheet());
    QTemporaryDir directory;
    check(directory.isValid(), "Filmstrip fixture needs a writable directory");
    ProjectPanel panel;
    panel.resize(1000, StyleTokens::Layout::kFilmstripHeight);
    panel.show();
    check(panel.height() == StyleTokens::Layout::kFilmstripHeight,
          "ProjectPanel should render as a fixed-height filmstrip");
    auto* filmstrip = panel.findChild<QScrollArea*>(
        QStringLiteral("filmstripScroll"));
    check(filmstrip &&
              filmstrip->horizontalScrollBarPolicy() == Qt::ScrollBarAsNeeded &&
              filmstrip->verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff,
          "Filmstrip should scroll horizontally without a vertical bar");
    auto* header = panel.findChild<QWidget*>(QStringLiteral("filmstripHeader"));
    check(header && header->width() == 112,
          "The scene filmstrip should keep the original fixed-width header");
    panel.setScene(ProcessingScene::SingleFrame);
    check(panel.currentScene() == ProcessingScene::SingleFrame,
          "Scene selector should round-trip through ProjectPanel");

    QStringList selections;
    QObject::connect(&panel, &ProjectPanel::fileSelected, &panel,
                     [&](const QString& path) {
                         check(panel.currentFilePath() == path,
                               "Selection observers should see the committed selection");
                         selections.append(path);
                     });
    const QString path = directory.filePath(QStringLiteral("first.ARW"));
    panel.addFiles({path});
    check(panel.filePaths() == QStringList{path} && selections == QStringList{path},
          "Import should add one source and select it once");

    panel.setReferenceFrame(path);
    const QString originalSignature = panel.processingSourceSignature();
    panel.toggleSelectedExclusion();
    check(panel.includedFilePaths() == QStringList{path},
          "Reference frame must not be excluded by the Space action");

    bool undoAvailable = false;
    int referenceChanges = 0;
    QObject::connect(&panel, &ProjectPanel::undoAvailabilityChanged,
                     [&](bool available, const QString&) {
                         undoAvailable = available;
                     });
    QObject::connect(&panel, &ProjectPanel::referenceFrameChanged,
                     [&]() { ++referenceChanges; });
    panel.removeSelected();
    check(panel.filePaths().isEmpty() && undoAvailable &&
              referenceChanges == 1 && selections == QStringList{path, QString()},
          "Removing the last source should clear the preview and expose undo");
    check(panel.undoLastRemoval() && panel.filePaths() == QStringList{path} &&
              !undoAvailable && referenceChanges == 2,
          "Undo should restore the removed source and clear the prompt");
    check(panel.processingSourceSignature() == originalSignature,
          "Undo should restore the processing-source signature");

    const QString secondPath = directory.filePath(QStringLiteral("second.ARW"));
    panel.addFiles({secondPath});
    check(panel.processingSourceSignature() != originalSignature,
          "Adding a source must invalidate the processing-source signature");

    panel.setReferenceFrame(path);
    panel.removeSelected();
    panel.setReferenceFrame(secondPath);
    check(panel.currentFilePath() == secondPath && selections.last() == secondPath,
          "Removing the selection should preview its nearest surviving frame");
    check(panel.undoLastRemoval() && panel.referenceFramePath() == path &&
              selections.last() == path && visibleCard(panel, path)->property("selected").toBool() &&
              !visibleCard(panel, secondPath)->property("selected").toBool(),
          "Undo should select the restored frame even when it takes the current index");
    panel.removeSelected();
    check(panel.referenceFramePath().isEmpty(),
          "Restoring a reference must not leave a second hidden reference");
    check(panel.undoLastRemoval() && panel.referenceFramePath() == path,
          "The reference should remain unique across repeated undo");

    QStringList changes;
    QObject::connect(&panel, &ProjectPanel::filesChanged, &panel,
                     [&] { changes.append(QStringLiteral("files")); });
    QObject::connect(&panel, &ProjectPanel::referenceFrameChanged, &panel,
                     [&] { changes.append(QStringLiteral("reference")); });
    panel.setReferenceFrame(QString());
    panel.setReferenceFrame(QString());
    check(panel.referenceFramePath().isEmpty() &&
              changes == QStringList{QStringLiteral("reference")},
          "Automatic reference should unpin once without changing source participation");
    const qsizetype priorSelections = selections.size();
    panel.toggleSelectedExclusion();
    check(panel.currentFilePath() == path && panel.filePaths() == QStringList{secondPath} &&
              selections.size() == priorSelections,
          "Excluding a source should leave its preview selected and only change participation");
    changes.clear();
    useContextAction(panel, visibleCard(panel, path), QStringLiteral("设为参考帧"));
    check(panel.referenceFramePath() == path && panel.includedFilePaths().contains(path) &&
              changes == QStringList{QStringLiteral("files"), QStringLiteral("reference")},
          "Pinning from the context menu must reinclude the source before publishing the reference");
    panel.setReferenceFrame(directory.filePath(QStringLiteral("unknown.dng")));
    check(panel.referenceFramePath() == path && changes.size() == 2,
          "An unknown reference path must not unpin the existing one");
    changes.clear();
    useContextAction(panel, visibleCard(panel, secondPath), QStringLiteral("设为参考帧"));
    check(panel.referenceFramePath() == secondPath &&
              changes == QStringList{QStringLiteral("reference")},
          "Pinning an included source should not publish a spurious files change");

    const QStringList lockedPaths = panel.filePaths();
    panel.setEditingEnabled(false);
    panel.removeSelected();
    panel.toggleSelectedExclusion();
    panel.setReferenceFrame(QString());
    panel.clearFiles();
    QKeyEvent selectSecond(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(visibleCard(panel, secondPath), &selectSecond);
    check(panel.filePaths() == lockedPaths && panel.referenceFramePath() == secondPath &&
              panel.currentFilePath() == secondPath && selections.last() == secondPath,
          "Processing lock should preserve browsing while blocking edits");
    panel.setEditingEnabled(true);
    changes.clear();
    selections.clear();
    panel.clearFiles();
    panel.clearFiles();
    check(panel.currentFilePath().isEmpty() && panel.referenceFramePath().isEmpty() &&
              panel.totalFileCount() == 0 && selections == QStringList{QString()} &&
              changes == QStringList{QStringLiteral("files"), QStringLiteral("reference")},
          "Clearing a project should publish empty selection and automatic reference once");

    panel.addFiles({path});
    panel.removeSelected();
    check(undoAvailable, "Removal should allow undo before a reimport");
    panel.addFiles({path, path});
    check(panel.filePaths() == QStringList{path} && !undoAvailable && !panel.undoLastRemoval(),
          "Reimporting a removed path must not allow undo to create duplicates");

    checkSourceSignature();
    checkAutomaticImport();
    checkThumbnailQueue();
    checkFilmstripPresentation();
    checkLongSequenceBrowsing();
    std::cout << "Project panel tests passed\n";
    return 0;
}
