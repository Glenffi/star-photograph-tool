#include "core/ImageExporter.h"
#include "ui/PreviewPanel.h"

#include <QApplication>
#include <QColor>
#include <QColorSpace>
#include <QElapsedTimer>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QThread>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

void check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

void processLayout() {
    QApplication::processEvents();
    QApplication::processEvents();
}

// Adjacent source pixels vary in both axes so incorrect GPU scaling,
// proxy substitution, and a one-pixel shift each give different colors.
void testActualPixelInspection() {
    constexpr int width = 3601;
    constexpr int height = 1703;
    auto data = std::make_shared<std::vector<uint16_t>>(
        static_cast<size_t>(width) * height * 3);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto* pixel = data->data() + (static_cast<size_t>(y) * width + x) * 3;
            pixel[0] = 220 + (x % 2) * 11000 + (x % 97) * 13;
            pixel[1] = 400 + (y % 2) * 17000 + (y % 103) * 22;
            pixel[2] = 1300 + ((x + y) % 4) * 3000 + (x % 240) * 10;
        }
    }
    QTemporaryDir files;
    check(files.isValid(), "Inspection fixture needs a writable temporary directory");
    const QString pngPath = files.filePath(QStringLiteral("comparison.png"));
    const QString tiffPath = files.filePath(QStringLiteral("comparison.tiff"));
    check(ImageExporter::exportRgb16(*data, width, height, pngPath, ImageExporter::Png8) &&
              ImageExporter::exportRgb16(*data, width, height, tiffPath, ImageExporter::Tiff16),
          "Inspection fixture should export through the normal save path");
    const QImage exported(pngPath);
    check(exported.size() == QSize(width, height) &&
              exported.colorSpace() == QColorSpace::SRgb,
          "The saved PNG should have the original dimensions and an sRGB profile");

    std::vector<uint16_t> historyData;
    int historyWidth = 0;
    int historyHeight = 0;
    check(ImageExporter::loadTiffRgb16(
              tiffPath, historyData, historyWidth, historyHeight, PreviewToneMapper::kDisplayLongSide),
          "The compatible TIFF history should decode to a bounded preview");
    const auto history = PreviewToneMapper::mapSrgb16(historyData, historyWidth, historyHeight);
    const QImage before(history.rgb.data(), history.width, history.height,
                        history.width * 3, QImage::Format_RGB888);

    PreviewPanel panel;
    panel.resize(590, 485);
    panel.show();
    const QString resultKey = QStringLiteral("result:inspection");
    panel.setFullResolutionSource(data, width, height);
    panel.loadRgb16BitComparison(before, *data, width, height, 0, 65535, resultKey);
    processLayout();
    auto* zoom = panel.findChild<QPushButton*>("previewZoom100");
    auto* zoomIn = panel.findChild<QPushButton*>("previewZoomIn");
    auto* science = panel.findChild<QPushButton*>("previewScientificStretch");
    auto* after = panel.findChild<QPushButton*>("previewAfter");
    auto* split = panel.findChild<QPushButton*>("previewSplit");
    auto* label = panel.findChild<QLabel*>("previewImageLabel");
    auto* status = panel.findChild<QLabel*>("previewPixelStatus");
    auto* scroll = panel.findChild<QScrollArea*>();
    check(zoom && zoomIn && science && after && split && label && status && scroll,
          "Inspection should expose its normal controls");
    const QImage preview = panel.currentImage();
    check(preview.size() == before.size() && preview.colorSpace() == QColorSpace::SRgb,
          "Current and history preview dimensions should agree");
    for (const QPoint& point : {QPoint(0, 0), QPoint(977, 431),
                                QPoint(1936, 1007), QPoint(2399, historyHeight - 1)}) {
        const int sourceX = static_cast<int>((point.x() + 0.5) * width / preview.width());
        const int sourceY = static_cast<int>((point.y() + 0.5) * height / preview.height());
        const QRgb expected = exported.pixel(sourceX, sourceY);
        check(preview.pixel(point) == expected && before.pixel(point) == expected,
              "Current and TIFF history previews should match the same PNG sample centers");
    }

    zoom->click();
    processLayout();
    const qreal dpr = label->devicePixelRatioF();
    check(label->pixmap().isNull() && std::abs(label->width() * dpr - width) < dpr,
          "100% should represent the full source coordinates without a whole-image pixmap");
    check(status->text().contains(QString::fromUtf8("原像素 100%")) &&
              status->text().contains(QStringLiteral("3601×1703")),
          "The status should identify actual pixels and the original dimensions");
    check(status->mapTo(&panel, QPoint()).y() >
              scroll->viewport()->mapTo(&panel, QPoint(0, scroll->viewport()->height() - 1)).y(),
          "Inspection status should stay outside the photo viewport");

    const auto nativeCenter = [&]() {
        return label->mapFrom(scroll->viewport(), scroll->viewport()->rect().center());
    };
    const auto measuredPixels = [&]() {
        const QImage grabbed = scroll->viewport()->grab().toImage();
        const QPoint labelOrigin = label->mapTo(scroll->viewport(), QPoint());
        const QPoint start(grabbed.width() / 2, grabbed.height() / 2);
        for (const QPoint& offset : {QPoint(0, 0), QPoint(1, 0), QPoint(0, 1), QPoint(4, 7)}) {
            const QPoint devicePoint = start + offset;
            const QPoint source = devicePoint - QPoint(
                static_cast<int>(std::floor(labelOrigin.x() * dpr + 0.5)),
                static_cast<int>(std::floor(labelOrigin.y() * dpr + 0.5)));
            if (grabbed.pixelColor(devicePoint) != exported.pixelColor(source)) {
                std::cerr << "DPR " << dpr << ", label origin " << labelOrigin.x()
                          << ',' << labelOrigin.y() << ", source " << source.x() << ','
                          << source.y() << ", RGB "
                          << grabbed.pixelColor(devicePoint).name().toStdString() << " expected "
                          << exported.pixelColor(source).name().toStdString() << '\n';
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (grabbed.pixelColor(devicePoint) ==
                            exported.pixelColor(source + QPoint(dx, dy))) {
                            std::cerr << "matching offset " << dx << ',' << dy << '\n';
                        }
                    }
                }
            }
            check(grabbed.pixelColor(devicePoint) == exported.pixelColor(source),
                  "Each painted device pixel should match its original 16-bit source coordinate");
        }
    };
    measuredPixels();

    const int originalLogicalWidth = label->width();
    zoomIn->click();
    QElapsedTimer animation;
    animation.start();
    while ((label->pixmap().isNull() || label->width() < originalLogicalWidth * 1.2) &&
           animation.elapsed() < 700) {
        processLayout();
        QThread::msleep(5);
    }
    check(label->width() > originalLogicalWidth,
          "Zooming in from native inspection should increase the displayed image size");
    zoom->click();
    processLayout();
    measuredPixels();

    const QPoint start = nativeCenter();
    const QPoint end = start - QPoint(87, 51);
    const auto sendDrag = [&](QEvent::Type type, const QPoint& position,
                              Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(position), QPointF(position),
                          label->mapToGlobal(position), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(label, &event);
    };
    sendDrag(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    sendDrag(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    sendDrag(QEvent::MouseButtonRelease, nativeCenter(), Qt::LeftButton, Qt::NoButton);
    processLayout();
    const QPoint panned = nativeCenter();
    check(panned.x() > start.x() && panned.y() > start.y(),
          "Dragging the image should move the source inspection location");
    measuredPixels();

    science->click();
    processLayout();
    check(science->isChecked() && status->text().contains(QString::fromUtf8("科学拉伸")) &&
              panel.currentImage() == preview,
          "Scientific stretch should label its display mode and retain the sRGB preview");
    split->click();
    processLayout();
    check(!science->isChecked() && !label->pixmap().isNull() &&
              status->text().contains(QString::fromUtf8("预览 100%")),
          "Split should use the matching sRGB proxies and accurately label their scale");
    after->click();
    processLayout();
    const QPoint centeredAfterSplit = nativeCenter();
    if ((centeredAfterSplit - panned).manhattanLength() > 4) {
        std::cerr << "Inspection center at DPR " << dpr << " moved from "
                  << panned.x() << ',' << panned.y() << " to "
                  << centeredAfterSplit.x() << ',' << centeredAfterSplit.y() << '\n';
    }
    check((centeredAfterSplit - panned).manhattanLength() <= 4,
          "Returning to original pixels should preserve the inspected position");
    measuredPixels();

    const auto dragImage = [&](const QPoint& delta) {
        const QPoint origin = nativeCenter() + delta / 2;
        sendDrag(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
        sendDrag(QEvent::MouseMove, origin - delta, Qt::NoButton, Qt::LeftButton);
        sendDrag(QEvent::MouseButtonRelease, nativeCenter(), Qt::LeftButton, Qt::NoButton);
    };
    const QPoint step(scroll->viewport()->width() / 2, scroll->viewport()->height() / 2);
    const auto dragToEdge = [&]() {
        for (int drag = 0; drag < 16; ++drag) dragImage(step);
    };
    dragToEdge();
    check(scroll->horizontalScrollBar()->value() == scroll->horizontalScrollBar()->maximum() &&
              scroll->verticalScrollBar()->value() == scroll->verticalScrollBar()->maximum(),
          "Dragging should reach the bottom-right inspection boundary");
    const QPoint edge = nativeCenter();
    constexpr int quickWidth = 1200;
    constexpr int quickHeight = 568;
    const std::vector<uint16_t> quick(static_cast<size_t>(quickWidth) * quickHeight * 3, 4000);
    const auto showQuickPreview = [&]() {
        panel.setFullResolutionSource({}, 0, 0);
        panel.loadRgb16BitComparison(before, quick, quickWidth, quickHeight, 0, 65535, resultKey);
        processLayout();
    };
    const auto showFormalResult = [&]() {
        panel.setFullResolutionSource(data, width, height);
        panel.loadRgb16BitComparison(before, *data, width, height, 0, 65535, resultKey);
        processLayout();
    };
    showQuickPreview();
    check(!label->pixmap().isNull() && science->isHidden(),
          "Quick preview should use its smaller scroll region");
    showFormalResult();
    if ((nativeCenter() - edge).manhattanLength() > 4) {
        const QPoint restored = nativeCenter();
        std::cerr << "DPR " << dpr << " edge " << edge.x() << ',' << edge.y()
                  << " restored " << restored.x() << ',' << restored.y()
                  << " zoom " << panel.zoom() << '\n';
    }
    check(label->pixmap().isNull() && (nativeCenter() - edge).manhattanLength() <= 4,
          "A quick preview must preserve the source inspection point near the bottom right");

    const auto proxyCenterInSource = [&]() {
        const QPoint proxyCenter = nativeCenter();
        return QPointF(proxyCenter.x() * width / (label->width() * dpr),
                       proxyCenter.y() * height / (label->height() * dpr)).toPoint();
    };
    showQuickPreview();
    dragImage(QPoint(-140, -65));
    const QPoint draggedProxyCenter = proxyCenterInSource();
    showFormalResult();
    check((nativeCenter() - draggedProxyCenter).manhattanLength() <= 4,
          "Panning the proxy should replace its remembered source inspection point");

    dragToEdge();
    showQuickPreview();
    zoomIn->click();
    animation.restart();
    while (panel.zoom() < 1.249 && animation.elapsed() < 700) {
        processLayout();
        QThread::msleep(5);
    }
    check(panel.zoom() >= 1.249, "The proxy zoom-in control should change magnification");
    zoom->click();
    processLayout();
    const QPoint zoomedProxyCenter = proxyCenterInSource();
    showFormalResult();
    check((nativeCenter() - zoomedProxyCenter).manhattanLength() <= 4,
          "Zooming the proxy should replace its remembered source inspection point");

    panel.setFullResolutionSource({}, 0, 0);
    processLayout();
    check(!label->pixmap().isNull() && science->isHidden(),
          "Invalidating the source should immediately remove original pixel inspection");
    panel.loadImage(before, QStringLiteral("history:inspection"));
    processLayout();
    zoom->click();
    processLayout();
    check(status->text().contains(QString::fromUtf8("只读历史预览 100%")) &&
              !label->pixmap().isNull() && science->isHidden(),
          "History should never inherit uncommitted original pixels or scientific stretch");
    std::cout << "Actual pixel inspection verified at DPR " << dpr << '\n';
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    PreviewPanel panel;
    panel.resize(1000, 640);
    panel.show();
    processLayout();

    constexpr int width = 400;
    constexpr int height = 200;
    QImage before(width, height, QImage::Format_RGB888);
    QImage after(width, height, QImage::Format_RGB888);
    before.fill(QColor(210, 35, 25));
    after.fill(QColor(20, 185, 90));

    panel.setComparisonImages(before, after);
    panel.setBeforeAfterMode(true);
    panel.fitToView();
    processLayout();

    auto* imageLabel = panel.findChild<QLabel*>("previewImageLabel");
    check(imageLabel != nullptr, "Preview image label should be discoverable");
    const QPixmap splitPixmap = imageLabel->pixmap();
    check(!splitPixmap.isNull(), "Split preview should render a pixmap");
    check(std::abs(
              static_cast<double>(splitPixmap.width()) /
                  splitPixmap.height() - 2.0) < 0.02,
          "Split preview should preserve one shared image coordinate space");

    const QImage splitImage = splitPixmap.toImage();
    const QColor left = splitImage.pixelColor(
        splitImage.width() / 4, splitImage.height() / 2);
    const QColor right = splitImage.pixelColor(
        splitImage.width() * 3 / 4, splitImage.height() / 2);
    check(left.red() > 180 && left.green() < 70,
          "Left pane should retain the complete before image");
    check(right.green() > 150 && right.red() < 70,
          "Right pane should retain the complete after image");

    const QPoint splitStart(splitPixmap.width() / 2,
                            splitPixmap.height() / 2);
    const QPoint splitEnd(splitPixmap.width() / 4,
                          splitPixmap.height() / 2);
    QMouseEvent splitPress(
        QEvent::MouseButtonPress, QPointF(splitStart), QPointF(splitStart),
        imageLabel->mapToGlobal(splitStart), Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(imageLabel, &splitPress);
    QMouseEvent splitMove(
        QEvent::MouseMove, QPointF(splitEnd), QPointF(splitEnd),
        imageLabel->mapToGlobal(splitEnd), Qt::NoButton,
        Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(imageLabel, &splitMove);
    QMouseEvent splitRelease(
        QEvent::MouseButtonRelease, QPointF(splitEnd), QPointF(splitEnd),
        imageLabel->mapToGlobal(splitEnd), Qt::LeftButton,
        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(imageLabel, &splitRelease);
    const QImage draggedSplit = imageLabel->pixmap().toImage();
    const QColor afterDivider = draggedSplit.pixelColor(
        draggedSplit.width() * 3 / 8, draggedSplit.height() / 2);
    check(afterDivider.green() > 150 && afterDivider.red() < 70,
          "Dragging the divider should update the shared-coordinate split");

    double selectedX = -1.0;
    double selectedY = -1.0;
    QObject::connect(&panel, &PreviewPanel::imagePointSelected,
                     [&](double x, double y) {
                         selectedX = x;
                         selectedY = y;
                     });
    panel.setPointSelectionActive(true);
    panel.setBeforeAfterMode(true);
    processLayout();
    const QPixmap selectionPixmap = imageLabel->pixmap();
    const QPoint localPoint(selectionPixmap.width() * 3 / 4,
                            selectionPixmap.height() / 2);
    const QPointF globalPoint = imageLabel->mapToGlobal(localPoint);
    QMouseEvent click(QEvent::MouseButtonPress, QPointF(localPoint),
                      QPointF(localPoint), globalPoint, Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(imageLabel, &click);
    check(std::abs(selectedX - 0.75) < 0.01 &&
              std::abs(selectedY - 0.5) < 0.01,
          "Manual gray-point selection should use pane-local split coordinates");

    std::vector<uint16_t> firstResult(
        static_cast<size_t>(width) * height * 3, 18000);
    std::vector<uint16_t> secondResult = firstResult;
    for (size_t index = 1; index < secondResult.size(); index += 3) {
        secondResult[index] = 26000;
    }

    panel.loadRgb16BitComparison(
        before, firstResult, width, height, 0, 65535);
    panel.resetZoom();
    panel.setBeforeAfterMode(true);
    processLayout();
    check(std::abs(panel.zoom() - 1.0) < 0.0001,
          "100% zoom should be active before a quick-preview refresh");

    panel.loadRgb16BitComparison(
        before, secondResult, width, height, 0, 65535);
    processLayout();
    check(std::abs(panel.zoom() - 1.0) < 0.0001,
          "Quick-preview refresh should preserve the user's 100% zoom");

    const QPixmap refreshedPixmap = imageLabel->pixmap();
    check(refreshedPixmap.width() == width,
          "Quick-preview refresh should preserve shared-coordinate split mode");

    panel.loadImage(before, QStringLiteral("source:first"));
    processLayout();
    panel.resetZoom();
    processLayout();
    panel.loadImage(after, QStringLiteral("source:second"));
    processLayout();
    panel.fitToView();
    processLayout();
    panel.loadImage(before, QStringLiteral("source:first"));
    processLayout();
    check(std::abs(panel.zoom() - 1.0) < 0.0001,
          "Returning to a source should restore its independent zoom state");

    panel.loadReadOnlyResultPreview(
        after, QStringLiteral("last-valid:test"),
        QString::fromUtf8("上次有效结果 · 只读"));
    processLayout();
    check(panel.isShowingResult() &&
              panel.currentContentKey() == QStringLiteral("last-valid:test"),
          "A failed rerun should be able to restore the last valid result "
          "as a bounded read-only preview");

    PreviewPanel maskPanel;
    maskPanel.resize(1000, 640);
    maskPanel.show();
    QImage groundScene(width, height, QImage::Format_RGB888);
    std::vector<uint8_t> automaticMask(
        static_cast<size_t>(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        uchar* row = groundScene.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int ridge = 96 + qRound(8.0 * std::sin(x * 0.03));
            const bool sky = y < ridge;
            row[x * 3] = static_cast<uchar>(sky ? 115 : 24);
            row[x * 3 + 1] = static_cast<uchar>(sky ? 132 : 38);
            row[x * 3 + 2] = static_cast<uchar>(sky ? 154 : 29);
            automaticMask[static_cast<size_t>(y) * width + x] =
                y < ridge + 26 ? 255 : 0;
        }
    }
    maskPanel.loadImage(groundScene);
    maskPanel.setMaskOverlay(automaticMask, width, height);
    processLayout();
    check(!maskPanel.hasEditedMask(),
          "Automatic detection alone should not be treated as a user edit");
    auto* maskImageLabel =
        maskPanel.findChild<QLabel*>("previewImageLabel");
    auto* undoButton =
        maskPanel.findChild<QPushButton*>("maskGroundHintUndo");
    check(maskImageLabel && undoButton && undoButton->isVisible(),
          "Ground-hint editing controls should appear with a detected mask");

    bool refinementFinished = false;
    QObject::connect(&maskPanel, &PreviewPanel::maskRefinementFinished,
                     [&](bool success) { refinementFinished = success; });
    const QPixmap maskPixmap = maskImageLabel->pixmap();
    const QPoint hintPoint(maskPixmap.width() / 2,
                           qRound(maskPixmap.height() * 0.60));
    const QPointF hintGlobal = maskImageLabel->mapToGlobal(hintPoint);
    QMouseEvent hintPress(
        QEvent::MouseButtonPress, QPointF(hintPoint), QPointF(hintPoint),
        hintGlobal, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(maskImageLabel, &hintPress);
    QMouseEvent hintRelease(
        QEvent::MouseButtonRelease, QPointF(hintPoint), QPointF(hintPoint),
        hintGlobal, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(maskImageLabel, &hintRelease);

    QElapsedTimer waitForRefinement;
    waitForRefinement.start();
    while (!refinementFinished && waitForRefinement.elapsed() < 3000) {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    check(refinementFinished && maskPanel.hasEditedMask(),
          "Releasing a rough ground stroke should asynchronously refine the mask");
    const std::vector<uint8_t>& editedMask = maskPanel.editedMask();
    check(editedMask[120U * width + width / 2] == 0,
          "The painted missed-ground region should be classified as ground");

    const QByteArray maskScreenshotPath = qgetenv(
        "STARPROCESSOR_MASK_EDITOR_SCREENSHOT");
    if (!maskScreenshotPath.isEmpty()) {
        check(maskPanel.grab().save(QString::fromUtf8(maskScreenshotPath)),
              "Mask editor test screenshot should be writable");
    }

    undoButton->click();
    processLayout();
    check(!maskPanel.hasEditedMask() &&
              maskPanel.editedMask() == automaticMask,
          "Undoing the only ground hint should restore automatic detection");

    int restoredNotifications = 0;
    QObject::connect(&maskPanel, &PreviewPanel::editedMaskChanged,
                     [&]() { ++restoredNotifications; });
    std::vector<uint8_t> restoredMask = automaticMask;
    restoredMask[120U * width + width / 2] = 0;
    maskPanel.loadImage(groundScene,
                        QStringLiteral("source:restored-mask"));
    maskPanel.restoreEditedMask(restoredMask, width, height);
    processLayout();
    check(maskPanel.hasEditedMask() &&
              maskPanel.editedMask() == restoredMask &&
              restoredNotifications == 0,
          "Returning to the mask source should restore the edited mask "
          "without changing its processing revision");

    const QByteArray screenshotPath = qgetenv(
        "STARPROCESSOR_PREVIEW_TEST_SCREENSHOT");
    if (!screenshotPath.isEmpty()) {
        check(panel.grab().save(QString::fromUtf8(screenshotPath)),
              "Preview test screenshot should be writable");
    }

    testActualPixelInspection();

    std::cout << "Preview panel tests passed\n";
    return 0;
}
