#pragma once

#include <QDir>
#include <QSettings>
#include <QTemporaryDir>

#include <stdexcept>

#ifdef Q_OS_WIN
#include <QUuid>
#include <qt_windows.h>
#endif

#if defined(Q_OS_MACOS) && defined(QT_SHARED)
// Include once per test executable. CFPreferences ignores setPath(NativeFormat).
QT_BEGIN_NAMESPACE
QSettings::QSettings(const QString& organization, const QString& application, QObject* parent)
    : QSettings(IniFormat, UserScope, organization, application, parent) {}
QT_END_NAMESPACE
#endif

namespace test {

#ifdef Q_OS_WIN
class IsolatedRegistry {
public:
    void install() {
        m_probe = (QStringLiteral("NebulensTests-") +
                   QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        m_path = L"Software\\" + m_probe;
        DWORD disposition = 0;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, m_path.c_str(), 0, nullptr,
                            REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr,
                            &m_key, &disposition) != ERROR_SUCCESS) {
            throw std::runtime_error("Cannot create an isolated settings key");
        }
        if (disposition != REG_CREATED_NEW_KEY) {
            RegCloseKey(m_key);
            m_key = nullptr;
            throw std::runtime_error("The isolated settings key already exists");
        }
        if (RegSetValueExW(m_key, m_probe.c_str(), 0, REG_NONE, nullptr, 0) != ERROR_SUCCESS) {
            throw std::runtime_error("Cannot mark the isolated settings key");
        }
        m_user = RegOverridePredefKey(HKEY_CURRENT_USER, m_key) == ERROR_SUCCESS;
        m_system = RegOverridePredefKey(HKEY_LOCAL_MACHINE, m_key) == ERROR_SUCCESS;
        if (!m_user || !m_system || !isIsolated()) {
            throw std::runtime_error("Cannot isolate the native settings registry");
        }
    }

    ~IsolatedRegistry() {
        if (m_system) RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
        if (m_user) RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (m_key) {
            RegCloseKey(m_key);
            RegDeleteTreeW(HKEY_CURRENT_USER, m_path.c_str());
        }
    }

    bool isIsolated() const {
        for (HKEY hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            DWORD size = 0;
            if (RegQueryValueExW(hive, m_probe.c_str(), nullptr, nullptr,
                                 nullptr, &size) != ERROR_SUCCESS) {
                return false;
            }
        }
        return true;
    }

private:
    std::wstring m_probe;
    std::wstring m_path;
    HKEY m_key = nullptr;
    bool m_user = false;
    bool m_system = false;
};
#endif

class IsolatedSettings {
public:
    IsolatedSettings() {
#if defined(Q_OS_MACOS) && !defined(QT_SHARED)
        throw std::runtime_error("These tests require shared Qt to isolate CFPreferences");
#endif
        if (!m_directory.isValid()) {
            throw std::runtime_error("Cannot create a temporary settings directory");
        }
#ifdef Q_OS_WIN
        m_registry.install();
#endif
        const QString userPath = m_directory.filePath(QStringLiteral("user"));
        const QString systemPath = m_directory.filePath(QStringLiteral("system"));
        for (const auto format : {QSettings::IniFormat, QSettings::NativeFormat}) {
            QSettings::setPath(format, QSettings::UserScope, userPath);
            QSettings::setPath(format, QSettings::SystemScope, systemPath);
        }
        QSettings::setDefaultFormat(QSettings::IniFormat);
        verify(QSettings("StarProcessor", "App"));
    }

    void verify(const QSettings& settings) const {
#ifdef Q_OS_WIN
        if (settings.format() == QSettings::NativeFormat && m_registry.isIsolated()) return;
#endif
#ifdef Q_OS_MACOS
        if (settings.format() != QSettings::IniFormat) {
            throw std::runtime_error("Application preferences still use native CFPreferences");
        }
#endif
        const QString scope = settings.scope() == QSettings::UserScope
            ? QStringLiteral("user") : QStringLiteral("system");
        const QString path = QDir::cleanPath(QDir::fromNativeSeparators(settings.fileName()));
        if (!path.startsWith(m_directory.filePath(scope) + QLatin1Char('/'))) {
            throw std::runtime_error("Application preferences are outside the temporary settings directory");
        }
    }

private:
    QTemporaryDir m_directory;
#ifdef Q_OS_WIN
    IsolatedRegistry m_registry;
#endif
};

} // namespace test
