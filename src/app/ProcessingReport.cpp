#include "ProcessingReport.h"
#include "workers/ProcessingWorker.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <algorithm>

ProcessingReport ProcessingReport::fromJob(const ProcessingWorker& job, ProcessingScene scene,
                                            const QString& method, int strength) {
    ProcessingReport report;
    report.path = job.outputFile();
    const auto count = job.outputFrameCount();
    const auto sources = job.orderedFilePaths();
    const auto reference = QFileInfo(job.selectedReferenceFrame()).fileName();
    QStringList lines;
    const bool failed = !job.errorString().isEmpty();
    if (job.wasCancelled() || failed) {
        report.summary = job.wasCancelled()
            ? QCoreApplication::translate("Nebulens", "本次处理已取消")
            : QCoreApplication::translate("Nebulens", "本次处理未完成");
        if (failed) lines << job.errorString();
        if (scene == ProcessingScene::Timelapse && !report.path.isEmpty())
            report.summary += QCoreApplication::translate("Nebulens", " · 已保留 %1 张").arg(count);
    } else {
        if (scene == ProcessingScene::SingleFrame) {
            report.summary = QCoreApplication::translate("Nebulens", "单张精修已保存 · %1").arg(reference);
        } else if (scene == ProcessingScene::Timelapse) {
            const auto& neighbors = job.timelapseSkyNeighborCounts();
            const auto single = std::count(neighbors.begin(), neighbors.end(), 0);
            report.summary = QCoreApplication::translate("Nebulens", "延时序列已保存 · %1 张").arg(count);
            if (strength == 0) {
                report.summary += QCoreApplication::translate("Nebulens", " · 未启用时域降噪");
            } else if (single == count) {
                report.summary += QCoreApplication::translate("Nebulens", " · 仅地景降噪，天空未对齐");
            } else if (single) {
                report.summary += QCoreApplication::translate("Nebulens", " · %1 张天空未降噪").arg(single);
            } else {
                report.summary += QCoreApplication::translate("Nebulens", " · 天空均有邻帧参与");
            }
            if (job.timelapseGroundProtectionDegraded())
                report.summary += QCoreApplication::translate("Nebulens", " · 未检测到地景，按全天空处理");
            lines << QCoreApplication::translate("Nebulens", "防闪烁修正 %1 张").arg(job.timelapseFlickerCorrectedFrames());
        } else if (scene == ProcessingScene::StarTrail) {
            report.summary = QCoreApplication::translate("Nebulens", "星轨已保存 · %1 张 · %2").arg(count).arg(method);
            if (job.skyGroundMaskSource() == QStringLiteral("star-trail-all-sky-fallback"))
                report.summary += QCoreApplication::translate("Nebulens", " · 未检测到地景，按全天空处理");
        } else {
            report.summary = QCoreApplication::translate("Nebulens", "已合成 %1 / %2 张").arg(count).arg(sources.size());
            if (!job.skippedFrames().empty())
                report.summary += QCoreApplication::translate("Nebulens", " · 跳过 %1 张").arg(job.skippedFrames().size());
            if (!job.qualityRejectedFiles().isEmpty())
                report.summary += QCoreApplication::translate("Nebulens", " · 质量排除 %1 张").arg(job.qualityRejectedFiles().size());
            lines << QCoreApplication::translate("Nebulens", "参考帧 %1 · %2").arg(reference, method);
            if (FrameQualityEvaluator::medianValidEllipticity(job.frameQualityMetrics()) >= 0.22)
                lines << QCoreApplication::translate("Nebulens", "星点偏长，请检查曝光拖线或镜头像差");
        }
        lines.prepend(QCoreApplication::translate("Nebulens", "%1 × %2 像素").arg(job.stackedWidth()).arg(job.stackedHeight()));
    }
    for (const auto& path : job.qualityRejectedFiles())
        lines << QCoreApplication::translate("Nebulens", "%1 · 质量未通过").arg(QFileInfo(path).fileName());
    for (const auto& f : job.skippedFrames())
        lines << QCoreApplication::translate("Nebulens", "%1 · %2").arg(QFileInfo(f.filePath).fileName(), f.reason);
    if (job.homographyFrameCount() + job.affineFrameCount() > 0) {
        lines << QCoreApplication::translate("Nebulens",
                 "对齐 · RMS %1 px，P95 %2 px，最低网格覆盖 %3%")
                     .arg(job.averageAlignmentRms(),0,'f',2).arg(job.worstAlignmentP95(),0,'f',2)
                     .arg(job.minimumAlignmentGridCoverage()*100.0,0,'f',0)
              << QStringLiteral("Affine %1  ·  Homography %2").arg(job.affineFrameCount()).arg(job.homographyFrameCount());
    }
    if (job.photometricNormalizedFrameCount() > 0)
        lines << QCoreApplication::translate("Nebulens", "光度匹配 %1 张 · 增益 %2–%3")
                     .arg(job.photometricNormalizedFrameCount()).arg(job.minimumPhotometricGain(),0,'f',3)
                     .arg(job.maximumPhotometricGain(),0,'f',3);
    if (!job.skyGroundMaskSource().isEmpty())
        lines << QCoreApplication::translate("Nebulens", "天空占比 %1% · %2")
                     .arg(job.skyGroundSkyFraction()*100.0,0,'f',1).arg(job.skyGroundMaskSource());
    if (job.stackingElapsedMs() > 0 && scenePolicy(scene).alignsStack)
        lines << QCoreApplication::translate("Nebulens", "堆栈耗时：%1 s").arg(job.stackingElapsedMs()/1000.0,0,'f',2);
    lines << job.calibrationPreflightWarnings() << job.generatedMasterFiles();
    if (!report.path.isEmpty()) lines << report.path;
    if (scene == ProcessingScene::Timelapse && strength > 0) {
        const auto& neighbors = job.timelapseSkyNeighborCounts();
        for (size_t i = 0; i < neighbors.size(); ++i)
            lines << QCoreApplication::translate("Nebulens", "%1 · 天空邻帧 %2 张")
                .arg(QFileInfo(sources.value(static_cast<int>(i))).fileName()).arg(neighbors[i]);
    }
    report.details = lines.join('\n');
    return report;
}
