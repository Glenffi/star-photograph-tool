#pragma once

#include <QString>
#include <QStringList>

class QFileDialog;
class QMimeData;
class QWidget;

namespace FileDialogUtils {

// Automatic imports accept camera files, not arbitrary documents. The explicit
// "All files" picker can still pass other formats directly to LibRaw.
bool isRawFileName(const QString& path);
QStringList droppedRawFiles(const QMimeData* mime);

// Qt's macOS template icons are nearly black inside Nebulens' dark non-native
// file dialog. Replace only the file-navigation toolbar icons and preserve the
// current platform style, translated labels, focus behavior, and shortcuts.
void applyToolbarIcons(QFileDialog& dialog);

QStringList getOpenFileNames(QWidget* parent, const QString& caption,
                             const QString& directory,
                             const QString& filter);
QString getOpenFileName(QWidget* parent, const QString& caption,
                        const QString& directory, const QString& filter);
QString getExistingDirectory(QWidget* parent, const QString& caption,
                             const QString& directory);

}  // namespace FileDialogUtils
