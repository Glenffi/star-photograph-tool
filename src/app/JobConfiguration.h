#pragma once

#include "core/FinishingPipeline.h"
#include "workers/ProcessingWorker.h"
#include "ui/ProcessingScene.h"

class ParamsPanel;

// Snapshot only controls active in this scene. Quick and final rendering
// consume the same finishing options, even while the user changes pages.
namespace JobConfiguration {
FinishingOptions finishing(ProcessingScene scene, const ParamsPanel& panel);
ProcessingWorker::Params capture(ProcessingScene scene, const ParamsPanel& panel,
                                 const FinishingOptions& finish);
}
