#include "ExportWorker.h"

#include <utility>

ExportWorker::ExportWorker(
    std::shared_ptr<const std::vector<uint16_t>> image,
    int width, int height, QString path,
    ImageExporter::Format format, QObject* parent)
    : QThread(parent)
    , m_image(std::move(image))
    , m_width(width)
    , m_height(height)
    , m_preferredPath(std::move(path))
    , m_format(format) {}

void ExportWorker::requestCancel() {
    m_cancelRequested.store(true);
}

void ExportWorker::run() {
    m_outputPath.clear();
    m_succeeded = false;
    m_wasCancelled = m_cancelRequested.load();
    if (m_wasCancelled || !m_image) return;
    m_succeeded = ImageExporter::exportNewRgb16(
        *m_image, m_width, m_height, m_preferredPath, m_format, m_outputPath,
        [this]() { return m_cancelRequested.load(); });
    m_wasCancelled = !m_succeeded && m_cancelRequested.load();
}
