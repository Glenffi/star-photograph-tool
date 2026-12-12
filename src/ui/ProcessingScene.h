#pragma once

#include <QMetaType>

enum class ProcessingScene {
    SingleFrame,
    Nightscape,
    DeepSky,
    SkyGround,
    StarTrail,
    Timelapse
};

Q_DECLARE_METATYPE(ProcessingScene)

// Shared by the filmstrip, inspector and job builder. A scene describes the
// permitted inputs, independently of which workflow page is being viewed.
struct ScenePolicy {
    int minimumFrames;
    bool alignsStack;
    bool groundMask;
    bool adjustments;
};

constexpr ScenePolicy scenePolicy(ProcessingScene scene) {
    switch (scene) {
    case ProcessingScene::SingleFrame: return {1, false, false, true};
    case ProcessingScene::DeepSky: return {2, true, false, true};
    case ProcessingScene::Nightscape:
    case ProcessingScene::SkyGround: return {2, true, true, true};
    case ProcessingScene::StarTrail: return {3, false, false, true};
    case ProcessingScene::Timelapse: return {3, false, false, false};
    }
    return {1, false, false, false};
}
