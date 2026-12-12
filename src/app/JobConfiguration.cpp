#include "app/JobConfiguration.h"
#include "ui/ParamsPanel.h"

FinishingOptions JobConfiguration::finishing(ProcessingScene scene, const ParamsPanel& panel) {
    if (!scenePolicy(scene).adjustments) return {};
    FinishingOptions options;
    options.noiseReductionEnabled =
        panel.noiseReductionEnabled();
    options.noiseReductionStrength =
        panel.noiseReductionStrength();
    options.modifiedCameraColorEnabled =
        panel.modifiedCameraColorEnabled();
    options.modifiedCameraColor.strength =
        panel.modifiedCameraColorStrength();
    options.modifiedCameraColor.neutralMode =
        panel.modifiedCameraColorMode();
    options.modifiedCameraColor.manualPointX =
        panel.modifiedCameraGrayPointX();
    options.modifiedCameraColor.manualPointY =
        panel.modifiedCameraGrayPointY();
    options.dehazeEnabled = panel.dewarpEnabled();
    options.dehazeStrength = panel.dewarpStrength();
    options.stretchEnabled = panel.stretchEnabled();
    options.basicAdjustments =
        panel.basicAdjustmentOptions();
    const bool separateGround = panel.skyGroundSeparationEnabled();
    options.skyGroundSeparation = separateGround ||
        (scene == ProcessingScene::StarTrail &&
         panel.starTrailProtectGround());
    options.groundDetailStrength = separateGround ? panel.groundDetailStrength() : 0;
    options.starDefringeEnabled =
        scene != ProcessingScene::StarTrail && panel.starDefringeEnabled();
    options.starDefringeStrength =
        panel.starDefringeStrength();
    options.starReductionEnabled =
        scene != ProcessingScene::StarTrail && panel.starReduceEnabled();
    options.starReductionStrength =
        panel.starReduceStrength();
    return options;
}

ProcessingWorker::Params JobConfiguration::capture(ProcessingScene scene, const ParamsPanel& panel,
                                                  const FinishingOptions& finish) {
    ProcessingWorker::Params params;
    params.singleFrameMode = scene == ProcessingScene::SingleFrame;
    params.timelapseMode = scene == ProcessingScene::Timelapse;
    params.starTrailMode = scene == ProcessingScene::StarTrail;
    params.deepSkyMode = scene == ProcessingScene::DeepSky;
    if (params.deepSkyMode) {
        params.darkFramePaths = panel.darkFramePaths();
        params.flatFramePaths = panel.flatFramePaths();
        params.biasFramePaths = panel.biasFramePaths();
        params.darkFlatFramePaths = panel.darkFlatFramePaths();
        params.masterDarkPath = panel.masterDarkPath();
        params.masterFlatPath = panel.masterFlatPath();
        params.masterBiasPath = panel.masterBiasPath();
        params.masterDarkFlatPath = panel.masterDarkFlatPath();
        params.saveGeneratedMasters = panel.saveGeneratedMasters();
    }
    if (params.timelapseMode) {
        params.timelapseWindowSize = panel.timelapseWindowSize();
        params.timelapseStrength = panel.timelapseStrength();
        params.timelapseMotionProtection =
            panel.timelapseMotionProtection();
        params.timelapseProtectGround =
            panel.timelapseProtectGround();
    }
    if (params.starTrailMode) {
        params.starTrailCometStrength =
            panel.starTrailCometStrength();
        params.starTrailReverse = panel.starTrailReverse();
        params.starTrailProtectGround =
            panel.starTrailProtectGround();
    }
    if (scenePolicy(scene).alignsStack) {
        params.stackMethod = panel.stackMethod();
        params.kappaValue = panel.kappaValue();
        params.autoRejectLowQualityFrames =
            panel.autoRejectLowQualityFrames();
    }
    params.photometricNormalizationEnabled =
        panel.photometricNormalizationEnabled();
    params.noiseReductionEnabled = finish.noiseReductionEnabled;
    params.noiseReductionStrength = finish.noiseReductionStrength;
    params.modifiedCameraColorEnabled = finish.modifiedCameraColorEnabled;
    params.modifiedCameraColor = finish.modifiedCameraColor;
    params.dewarpEnabled = finish.dehazeEnabled;
    params.dewarpStrength = finish.dehazeStrength;
    params.stretchEnabled = finish.stretchEnabled;
    params.basicAdjustments = finish.basicAdjustments;
    params.starDefringeEnabled = finish.starDefringeEnabled;
    params.starDefringeStrength = finish.starDefringeStrength;
    params.starReduceEnabled = finish.starReductionEnabled;
    params.starReduceStrength = finish.starReductionStrength;
    params.outputFormat = panel.outputFormat();
    params.outputPath = panel.outputPath();
    params.skyGroundSepEnabled = finish.skyGroundSeparation && !params.starTrailMode;
    if (params.skyGroundSepEnabled) {
        params.skyGroundMode = panel.skyGroundMode();
        if (params.skyGroundMode == SkyGroundMask::UserMask)
            params.userMaskPath = panel.userMaskPath();
        params.featherRadius = panel.featherRadius();
        params.groundStackMethod = panel.groundStackMethod();
        params.groundDetailStrength = finish.groundDetailStrength;
    } else {
        params.groundDetailStrength = 0;
    }
    return params;
}
