// SPDX-License-Identifier: BSD-3-Clause
// Copyright 2026 Nitrux Latinoamericana S.C. <hello@nxos.org>

#pragma once

#include "NutsExport.h"
#include "Types.h"
#include <QString>
#include <QObject>
#include <QProcess>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <functional>
#include <initializer_list>

namespace Nuts {

class NUTS_EXPORT SystemInterface : public QObject {
    Q_OBJECT

public:
    explicit SystemInterface(QObject* parent = nullptr);

    // System information
    SystemInfo getSystemInfo();
    QString getRootPartition();
    QString getPartitionLabel(const QString& device);
    QString getPartitionFilesystem(const QString& device);
    bool isOverlayActive();

    // Connectivity checks
    bool checkInternetConnectivity();
    bool checkGitHubConnectivity();

    // Partition operations
    bool mountPartition(const QString& device, const QString& mountPoint);
    bool unmountPartition(const QString& mountPoint);
    bool isMounted(const QString& mountPoint);

    // Overlay operations
    bool executeInOverlay(const QStringList& command, QString& output, QString& error);

    // Long-running variant for the single agent call.
    // Timeout defaults to 7200000 ms (2 hours) to cover the full update pipeline.
    bool executeInOverlayAgent(const QStringList& command, QString& output,
                               QString& error, int timeout = 7200000,
                               const std::function<void(const QString&)>& outputHandler = {});

    // File operations
    bool downloadFile(const QString& url, const QString& destination);
    QString calculateMD5(const QString& filePath);
    QString calculateSHA256(const QString& filePath);
    bool verifyChecksum(const QString& filePath, const QString& expectedChecksum);

    // NEW: Security Verification
    bool verifyGPGSignature(const QString& dataFile, const QString& signatureFile);
    bool verifyGPGSignature(const QString& dataFile, const QString& signatureFile, QString& failure);

    qint64 getRemoteFileSize(const QString& url);
    int testMirrorLatency(const QString& url, int timeout = 5000);

    // Directory operations
    bool createDirectory(const QString& path);
    bool createSecureDirectory(const QString& path);
    bool enforceSecurePermissions(const QString& path);
    bool directoryExists(const QString& path);
    qint64 getDirectorySize(const QString& path);
    qint64 getAvailableSpace(const QString& path);

    // Security validation
    // When logError is false the function returns false silently; use this
    // when the result is combined with a second OR-condition validatePath()
    // call to avoid a spurious security log on the first failing attempt.
    bool validatePath(const QString& path, const QString& allowedPrefix,
                      bool logError = true);
    bool validateURL(const QString& url);
    QString sanitizeVersionString(const QString& version);

    // Command execution
    bool executeCommand(const QString& program, const QStringList& arguments,
                       QString& output, QString& error, int timeout = 120000);
    bool executeCommand(const char* program, std::initializer_list<const char*> arguments,
                       QString& output, QString& error, int timeout = 120000);
    bool executeCommand(const char* program, const QStringList& arguments,
                       QString& output, QString& error, int timeout = 120000);

Q_SIGNALS:
    void downloadProgress(int percentage, qint64 bytesReceived, qint64 bytesTotal);
    void commandOutput(const QString& output);

private:
    bool runCommand(const QString& program, const QStringList& arguments, QString& output,
                    QString& error, QProcess::ProcessError& processError, int timeout = 120000);
    bool executeCommandAsync(const QString& program, const QStringList& arguments,
                            std::function<void(QProcess*)> callback);

    QNetworkAccessManager* m_networkManager{nullptr};
};

} // namespace Nuts
