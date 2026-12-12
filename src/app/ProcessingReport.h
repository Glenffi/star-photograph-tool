#pragma once
#include "ui/ProcessingScene.h"
#include <QString>

class ProcessingWorker;

struct ProcessingReport {
    QString summary;
    QString details;
    QString path;

    static ProcessingReport fromJob(const ProcessingWorker& worker,
                                    ProcessingScene scene,
                                    const QString& method, int strength);
};
