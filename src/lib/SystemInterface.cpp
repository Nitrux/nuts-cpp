// SPDX-License-Identifier: BSD-3-Clause
// Copyright 2026 Nitrux Latinoamericana S.C. <hello@nxos.org>

#include "nuts/SystemInterface.h"
#include "nuts/Logger.h"
#include "nuts/Config.h"
#include <QFile>
#include <QTextStream>
#include <QDir>
#include <QStorageInfo>
#include <QCryptographicHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QEventLoop>
#include <QTimer>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRegularExpression>
#include <limits>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace {
qint64 parseContentRangeSize(const QByteArray& rawHeader) {
    if (rawHeader.isEmpty()) {
        return 0;
    }

    const QRegularExpression matchExpression(QStringLiteral("bytes\\s+\\d+-\\d+/(\\d+|\\*)"));
    const QRegularExpressionMatch match = matchExpression.match(QString::fromLatin1(rawHeader));
    if (!match.hasMatch()) {
        return 0;
    }

    const QString total = match.captured(1);
    if (total == QStringLiteral("*")) {
        return 0;
    }

    bool ok = false;
    const qint64 size = total.toLongLong(&ok);
    return ok ? size : 0;
}

qint64 extractRemoteSize(QNetworkReply* reply, bool preferContentRange) {
    if (!reply || reply->error() != QNetworkReply::NoError) {
        return 0;
    }

    if (preferContentRange) {
        const qint64 rangeSize = parseContentRangeSize(reply->rawHeader(QByteArrayLiteral("Content-Range")));
        if (rangeSize > 0) {
            return rangeSize;
        }
    }

    const qint64 contentLength = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    if (contentLength > 0) {
        return contentLength;
    }

    if (!preferContentRange) {
        const qint64 rangeSize = parseContentRangeSize(reply->rawHeader(QByteArrayLiteral("Content-Range")));
        if (rangeSize > 0) {
            return rangeSize;
        }
    }

    return 0;
}
}

namespace Nuts {

SystemInterface::SystemInterface(QObject* parent)
    : QObject(parent) {
}

static QStringList toQStringList(std::initializer_list<const char*> arguments)
{
    QStringList list;
    list.reserve(static_cast<qsizetype>(arguments.size()));
    for (const char* argument : arguments)
        list.append(QString::fromUtf8(argument));
    return list;
}

bool SystemInterface::executeCommand(const char* program, std::initializer_list<const char*> arguments,
                                     QString& output, QString& error, int timeout)
{
    return executeCommand(QString::fromUtf8(program), toQStringList(arguments), output, error, timeout);
}

bool SystemInterface::executeCommand(const char* program, const QStringList& arguments,
                                     QString& output, QString& error, int timeout)
{
    return executeCommand(QString::fromUtf8(program), arguments, output, error, timeout);
}

bool SystemInterface::executeCommand(const QString& program, const QStringList& arguments,
                                     QString& output, QString& error, int timeout) {
    QProcess::ProcessError processError;
    return runCommand(program, arguments, output, error, processError, timeout);
}

bool SystemInterface::runCommand(const QString& program, const QStringList& arguments, QString& output,
                                 QString& error, QProcess::ProcessError& processError, int timeout) {
    // Log the full command being run for troubleshooting
    QString cmdLine = program + (arguments.isEmpty() ? QString() : QStringLiteral(" ") + arguments.join(QStringLiteral(" ")));
    Logger::instance().debug(QStringLiteral("EXEC: ") + cmdLine);

    QProcess process;
    process.start(program, arguments);

    if (!process.waitForFinished(timeout)) {
        processError = process.error();
        error = processError == QProcess::Timedout ? QStringLiteral("Command timed out") : process.errorString();
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
        Logger::instance().debug(cmdLine + QStringLiteral(": ") + error);
        return false;
    }

    output = QString::fromUtf8(process.readAllStandardOutput());
    error = QString::fromUtf8(process.readAllStandardError());

    processError = process.error();
    int exitCode = process.exitCode();
    if (!output.trimmed().isEmpty())
        Logger::instance().debug(QStringLiteral("STDOUT: ") + output.trimmed());
    if (!error.trimmed().isEmpty())
        Logger::instance().debug(QStringLiteral("STDERR: ") + error.trimmed());
    Logger::instance().debug(QStringLiteral("EXIT(%1): %2").arg(exitCode).arg(cmdLine));

    return process.exitStatus() == QProcess::NormalExit && exitCode == 0;
}

SystemInfo SystemInterface::getSystemInfo() {
    SystemInfo info;

    // Read /etc/lsb-release
    QFile lsbFile(QStringLiteral("/etc/lsb-release"));
    if (lsbFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&lsbFile);
        while (!in.atEnd()) {
            QString line = in.readLine();
            if (line.startsWith(QStringLiteral("DISTRIB_ID="))) {
                info.distribution = line.mid(11).remove(QStringLiteral("\""));
            } else if (line.startsWith(QStringLiteral("DISTRIB_RELEASE="))) {
                info.version = line.mid(16).remove(QStringLiteral("\""));
            }
        }
        lsbFile.close();
    }

    info.rootPartition = getRootPartition();
    if (!info.rootPartition.isEmpty()) {
        info.rootLabel = getPartitionLabel(info.rootPartition);
        info.rootFilesystem = getPartitionFilesystem(info.rootPartition);
    }

    info.overlayActive = isOverlayActive();

    return info;
}

QString SystemInterface::getRootPartition() {
    QString output, error;

    if (executeCommand("/usr/bin/findmnt", QStringList{QStringLiteral("-n"), QStringLiteral("-o"), QStringLiteral("SOURCE"), QStringLiteral("/media/root-ro")}, output, error)) {
        return output.trimmed();
    }

    if (executeCommand("/usr/bin/findmnt", QStringList{QStringLiteral("-n"), QStringLiteral("-o"), QStringLiteral("SOURCE"), QStringLiteral("/")}, output, error)) {
        return output.trimmed();
    }

    return QString();
}

QString SystemInterface::getPartitionLabel(const QString& device) {
    QString output, error;
    if (executeCommand("/usr/sbin/blkid", QStringList{QStringLiteral("-o"), QStringLiteral("value"), QStringLiteral("-s"), QStringLiteral("LABEL"), device}, output, error)) {
        return output.trimmed();
    }
    return QString();
}

QString SystemInterface::getPartitionFilesystem(const QString& device) {
    QString output, error;
    if (executeCommand("/usr/sbin/blkid", QStringList{QStringLiteral("-o"), QStringLiteral("value"), QStringLiteral("-s"), QStringLiteral("TYPE"), device}, output, error)) {
        return output.trimmed();
    }
    return QString();
}

bool SystemInterface::isOverlayActive() {
    QString output, error;
    return executeCommand("/usr/bin/mount", QStringList{}, output, error) && output.contains(QStringLiteral("overlayroot"));
}

bool SystemInterface::checkInternetConnectivity() {
    QNetworkAccessManager manager;
    
    QUrl url(Config::instance().connectivityCheckUrl());
    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply* reply = manager.head(request);

    QEventLoop loop;
    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    timeoutTimer.setInterval(15000);

    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

    timeoutTimer.start();
    loop.exec();

    bool result = (reply->error() == QNetworkReply::NoError && timeoutTimer.isActive());
    timeoutTimer.stop();
    reply->deleteLater();

    if (result) {
        Logger::instance().success("Internet connectivity check passed");
    } else {
        Logger::instance().error("Internet connectivity check failed");
    }

    return result;
}

bool SystemInterface::checkGitHubConnectivity() {
    QNetworkAccessManager manager;

    QUrl url(Config::instance().githubConnectivityCheckUrl());
    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply* reply = manager.head(request);

    QEventLoop loop;
    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    timeoutTimer.setInterval(15000);

    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

    timeoutTimer.start();
    loop.exec();

    bool result = (reply->error() == QNetworkReply::NoError && timeoutTimer.isActive());
    timeoutTimer.stop();
    reply->deleteLater();

    if (result) {
        Logger::instance().success("GitHub connectivity check passed");
    } else {
        Logger::instance().error("GitHub connectivity check failed");
    }

    return result;
}

bool SystemInterface::mountPartition(const QString& device, const QString& mountPoint) {
    QString output, error;

    if (!directoryExists(mountPoint)) {
        if (!createDirectory(mountPoint)) {
            Logger::instance().error(QStringLiteral("Failed to create mount point: ") + mountPoint);
            return false;
        }
    }

    bool result = executeCommand(QStringLiteral("/usr/bin/mount"), QStringList{QStringLiteral("-t"), QStringLiteral("auto"), device, mountPoint}, output, error);

    if (result) {
        Logger::instance().info(QStringLiteral("Mounted ") + device + QStringLiteral(" to ") + mountPoint);
    } else {
        Logger::instance().error(QStringLiteral("Failed to mount ") + device + QStringLiteral(": ") + error);
    }

    return result;
}

bool SystemInterface::unmountPartition(const QString& mountPoint) {
    QString output, error;
    bool result = executeCommand(QStringLiteral("/usr/bin/umount"), QStringList{mountPoint}, output, error);

    if (result) {
        Logger::instance().info(QStringLiteral("Unmounted ") + mountPoint);
    } else {
        Logger::instance().error(QStringLiteral("Failed to unmount ") + mountPoint + QStringLiteral(": ") + error);
    }

    return result;
}

bool SystemInterface::isMounted(const QString& mountPoint) {
    QString output, error;
    return executeCommand(QStringLiteral("/usr/bin/mountpoint"), QStringList{QStringLiteral("-q"), mountPoint}, output, error);
}

bool SystemInterface::executeInOverlay(const QStringList& command, QString& output, QString& error) {
    QString program = QStringLiteral("/usr/sbin/overlayroot-chroot");
    return executeCommand(program, command, output, error, 600000);
}

bool SystemInterface::executeInOverlayAgent(const QStringList& command,
                                            QString& output, QString& error,
                                            int timeout,
                                            const std::function<void(const QString&)>& outputHandler) {
    // One long-running call that executes nuts-agent inside the chroot.
    // The extended timeout (default 2 hours) covers the full OTA pipeline:
    // partition mounting, multi-gigabyte download, dpkg unpack + configure.
    Logger::instance().info(
        QStringLiteral("Launching nuts-agent in chroot (timeout %1s)").arg(timeout / 1000));

    const QString program = QStringLiteral("/usr/sbin/overlayroot-chroot");
    const QString cmdLine = program + (command.isEmpty() ? QString() : QStringLiteral(" ") + command.join(QStringLiteral(" ")));
    Logger::instance().debug(QStringLiteral("EXEC: ") + cmdLine);

    output.clear();
    error.clear();

    QProcess process;
    process.start(program, command);

    if (!process.waitForStarted()) {
        error = process.errorString();
        Logger::instance().debug(QStringLiteral("EXEC START FAILED: ") + cmdLine + QStringLiteral(": ") + error);
        return false;
    }

    QByteArray pendingOutput;
    auto drainOutput = [&]() {
        const QByteArray chunk = process.readAllStandardOutput();
        if (chunk.isEmpty())
            return;

        output += QString::fromUtf8(chunk);
        pendingOutput += chunk;

        qsizetype newlineIndex = -1;
        while ((newlineIndex = pendingOutput.indexOf('\n')) >= 0) {
            QByteArray line = pendingOutput.left(newlineIndex);
            pendingOutput.remove(0, newlineIndex + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            if (outputHandler)
                outputHandler(QString::fromUtf8(line));
        }
    };

    QElapsedTimer timer;
    timer.start();
    while (process.state() != QProcess::NotRunning) {
        const qint64 remaining = static_cast<qint64>(timeout) - timer.elapsed();
        if (remaining <= 0) {
            process.kill();
            process.waitForFinished();
            drainOutput();
            error = QStringLiteral("Command timed out");
            Logger::instance().debug(QStringLiteral("EXEC TIMEOUT: ") + cmdLine);
            return false;
        }

        process.waitForReadyRead(static_cast<int>(qMin<qint64>(remaining, std::numeric_limits<int>::max())));
        drainOutput();

        // Drain stderr while the agent is running so a verbose child cannot
        // block on a full pipe.  It is retained for the caller after exit.
        error += QString::fromUtf8(process.readAllStandardError());
    }

    process.waitForFinished();
    drainOutput();
    error += QString::fromUtf8(process.readAllStandardError());

    if (!pendingOutput.isEmpty() && outputHandler)
        outputHandler(QString::fromUtf8(pendingOutput));

    const int exitCode = process.exitCode();
    if (!output.trimmed().isEmpty())
        Logger::instance().debug(QStringLiteral("STDOUT: ") + output.trimmed());
    if (!error.trimmed().isEmpty())
        Logger::instance().debug(QStringLiteral("STDERR: ") + error.trimmed());
    Logger::instance().debug(QStringLiteral("EXIT(%1): %2").arg(exitCode).arg(cmdLine));

    return exitCode == 0;
}

bool SystemInterface::downloadFile(const QString& url, const QString& destination) {
    Logger::instance().info(QStringLiteral("Downloading: ") + url);

    // Validate URL scheme (only allow HTTP/HTTPS)
    if (!validateURL(url)) {
        Logger::instance().error("SECURITY: Download blocked - invalid URL");
        return false;
    }

    // Prefer axel for multi-connection downloading.
    if (QFile::exists(QStringLiteral("/usr/bin/axel"))) {
        // Always remove any stale destination before axel writes it.
        QFile::remove(destination);
        QString output, error;
        bool ok = executeCommand(QStringLiteral("/usr/bin/axel"),
                                 QStringList{QStringLiteral("-n"), QStringLiteral("10"), QStringLiteral("-o"), destination, url},
                                 output, error,
                                 3600000);
        if (ok && QFile::exists(destination)) {
            Logger::instance().success(QStringLiteral("Downloaded: ") + QFileInfo(destination).fileName());
            return true;
        }
        Logger::instance().warning("axel download failed, falling back to QNetworkAccessManager");
        QFile::remove(destination);
    }

    // Fallback: single-connection streaming via QNetworkAccessManager.
    QFile::remove(destination  + QStringLiteral(".partial"));

    QNetworkAccessManager manager;

    QUrl qurl(url);
    QNetworkRequest request(qurl);
    request.setTransferTimeout(600000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QString partialPath = destination  + QStringLiteral(".partial");
    QFile outFile(partialPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        Logger::instance().error(QStringLiteral("Failed to open partial file for writing: ") + partialPath);
        return false;
    }

    QNetworkReply* reply = manager.get(request);

    QEventLoop loop;
    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    timeoutTimer.setInterval(600000);

    bool writeError = false;

    // Stream data to disk as it arrives — never buffer the full file in memory
    connect(reply, &QNetworkReply::readyRead, this, [&]() {
        QByteArray chunk = reply->read(1024 * 1024); // 1 MB chunks
        if (outFile.write(chunk) != chunk.size()) {
            Logger::instance().error("Disk write error while downloading");
            writeError = true;
            loop.quit();
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this,
            [this](qint64 bytesReceived, qint64 totalBytes) {
        int percentage = (totalBytes > 0) ? (bytesReceived * 100 / totalBytes) : 0;
        Q_EMIT downloadProgress(percentage, bytesReceived, totalBytes);
    });

    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

    timeoutTimer.start();
    loop.exec();

    outFile.close();

    bool result = false;

    if (!writeError && reply->error() == QNetworkReply::NoError && timeoutTimer.isActive()) {
        if (QFile::exists(destination)) {
            QFile::remove(destination);
        }
        if (QFile::rename(partialPath, destination)) {
            result = true;
            Logger::instance().success(QStringLiteral("Downloaded: ") + QFileInfo(destination).fileName());
        } else {
            Logger::instance().error(QStringLiteral("Failed to rename partial file to: ") + destination);
        }
    } else {
        QString err = reply->errorString();
        if (!timeoutTimer.isActive()) {
            err = QStringLiteral("Download timed out");
        }
        if (!writeError) {
            Logger::instance().error(QStringLiteral("Download failed: ") + err);
        }
    }

    timeoutTimer.stop();
    reply->deleteLater();

    return result;
}

QString SystemInterface::calculateMD5(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        Logger::instance().error(QStringLiteral("Failed to open file for checksum: ") + filePath);
        return QString();
    }

    QCryptographicHash hash(QCryptographicHash::Md5);
    if (hash.addData(&file)) {
        return QString::fromLatin1(hash.result().toHex());
    }

    return QString();
}

QString SystemInterface::calculateSHA256(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        Logger::instance().error(QStringLiteral("Failed to open file for SHA256: ") + filePath);
        return QString();
    }

    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (hash.addData(&file)) {
        return QString::fromLatin1(hash.result().toHex());
    }

    return QString();
}

bool SystemInterface::verifyChecksum(const QString& filePath, const QString& expectedChecksum) {
    QString actualChecksum;

    if (expectedChecksum.length() == 64) {
        actualChecksum = calculateSHA256(filePath);
    } else if (expectedChecksum.length() == 32) {
        actualChecksum = calculateMD5(filePath);
    } else {
        Logger::instance().error("Invalid checksum format (expected 32 or 64 hex chars)");
        return false;
    }

    if (actualChecksum.isEmpty()) {
        return false;
    }

    bool matches = actualChecksum.compare(expectedChecksum, Qt::CaseInsensitive) == 0;

    if (matches) {
        Logger::instance().success(QStringLiteral("Checksum verification passed for ") + QFileInfo(filePath).fileName());
    } else {
        Logger::instance().error(QStringLiteral("Checksum verification failed for ") + QFileInfo(filePath).fileName());
        Logger::instance().error(QStringLiteral("Expected: ") + expectedChecksum);
        Logger::instance().error(QStringLiteral("Actual: ") + actualChecksum);
    }

    return matches;
}

bool SystemInterface::verifyGPGSignature(const QString& dataFile, const QString& signatureFile) {
    QString failure;
    return verifyGPGSignature(dataFile, signatureFile, failure);
}

bool SystemInterface::verifyGPGSignature(const QString& dataFile, const QString& signatureFile, QString& failure) {
    failure.clear();
    const QString publicKeyRing = QStringLiteral("/usr/share/nuts/keys/nitrux-updates.gpg");

    if (!QFile::exists(publicKeyRing)) {
        failure = QStringLiteral("Update keyring not found");
        Logger::instance().error(QStringLiteral("CRITICAL: Public keyring not found at ") + publicKeyRing);
        Logger::instance().error("Cannot verify update authenticity without the public key.");
        return false;
    }

    QString program = QStringLiteral("/usr/bin/gpgv");
    
    QStringList args;
    args << QStringLiteral("--status-fd") << QStringLiteral("1")
         << QStringLiteral("--keyring") << publicKeyRing
         << signatureFile
         << dataFile;

    QString output, error;
    QProcess::ProcessError processError;
    bool result = runCommand(program, args, output, error, processError);

    if (result) {
        Logger::instance().success(QStringLiteral("GPG signature verified successfully for ") + QFileInfo(dataFile).fileName());
    } else {
        if (processError == QProcess::FailedToStart)
            failure = QStringLiteral("Failed to start gpgv");
        else if (processError == QProcess::Timedout)
            failure = QStringLiteral("Update signature verification timed out");
        else if (output.contains(QStringLiteral("[GNUPG:] BADSIG ")))
            failure = QStringLiteral("Invalid update signature");
        else
            failure = QStringLiteral("Failed to verify the update signature");
        Logger::instance().error("SECURITY ALERT: GPG signature verification FAILED");
        Logger::instance().error(QStringLiteral("GPGv Output: ") + error);
    }

    return result;
}

qint64 SystemInterface::getRemoteFileSize(const QString& url) {
    const QUrl qurl(url);

    auto probe = [&](bool useRangeRequest) -> qint64 {
        QNetworkAccessManager manager;
        QNetworkRequest request(qurl);
        request.setTransferTimeout(10000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

        if (useRangeRequest) {
            request.setRawHeader(QByteArrayLiteral("Range"), QByteArrayLiteral("bytes=0-0"));
            request.setRawHeader(QByteArrayLiteral("Accept-Encoding"), QByteArrayLiteral("identity"));
        }

        QNetworkReply* reply = useRangeRequest ? manager.get(request) : manager.head(request);

        QEventLoop loop;
        QTimer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        timeoutTimer.setInterval(15000);

        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

        timeoutTimer.start();
        loop.exec();

        qint64 fileSize = 0;

        if (reply->error() == QNetworkReply::NoError && timeoutTimer.isActive()) {
            fileSize = extractRemoteSize(reply, useRangeRequest);
            if (useRangeRequest && fileSize <= 0) {
                const qint64 contentLength = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
                if (contentLength > 1) {
                    fileSize = contentLength;
                }
            }
        }

        timeoutTimer.stop();
        reply->deleteLater();
        return fileSize;
    };

    qint64 fileSize = probe(false);
    if (fileSize <= 0) {
        fileSize = probe(true);
    }

    return fileSize;
}

int SystemInterface::testMirrorLatency(const QString& url, int timeout) {
    QNetworkAccessManager manager;
    QUrl qurl(url);
    QNetworkRequest request(qurl);
    request.setTransferTimeout(timeout);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    // Use HEAD request for minimal data transfer
    QElapsedTimer timer;
    timer.start();

    QNetworkReply* reply = manager.head(request);

    QEventLoop loop;
    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    timeoutTimer.setInterval(timeout);

    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

    timeoutTimer.start();
    loop.exec();

    int latency = -1; // -1 indicates failure/timeout

    if (reply->error() == QNetworkReply::NoError && timeoutTimer.isActive()) {
        latency = timer.elapsed();
    }

    timeoutTimer.stop();
    reply->deleteLater();

    return latency;
}

bool SystemInterface::createDirectory(const QString& path) {
    QDir dir;
    bool result = dir.mkpath(path);

    if (result) {
        Logger::instance().info(QStringLiteral("Created directory: ") + path);
    } else {
        Logger::instance().error(QStringLiteral("Failed to create directory: ") + path);
    }

    return result;
}

bool SystemInterface::createSecureDirectory(const QString& path) {
    QDir dir;
    // mkpath returns true if directory exists or was created
    if (!dir.mkpath(path)) {
        Logger::instance().error(QStringLiteral("Failed to create secure directory: ") + path);
        return false;
    }
    
    // Immediately enforce permissions and ownership
    return enforceSecurePermissions(path);
}

bool SystemInterface::enforceSecurePermissions(const QString& path) {
    QByteArray encodedPath = QFile::encodeName(path);
    const char* pathStr = encodedPath.constData();

    // Open file descriptor, failing if it's a symlink (O_NOFOLLOW)
    int fd = ::open(pathStr, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd == -1) {
        Logger::instance().error(QStringLiteral("SECURITY: Failed to open directory securely (possible symlink or non-existent): ") + path);
        return false;
    }

    struct stat st;
    if (::fstat(fd, &st) == -1) {
        Logger::instance().error(QStringLiteral("Failed to fstat directory: ") + path);
        ::close(fd);
        return false;
    }

    // Ensure ownership is root (0). Use fchown on the file descriptor.
    if (st.st_uid != 0) {
        Logger::instance().warning(QStringLiteral("Directory not owned by root! Attempting to seize ownership: ") + path);
        
        if (::fchown(fd, 0, 0) != 0) {
             Logger::instance().error("SECURITY FAILURE: Failed to claim ownership of directory. Aborting.");
             ::close(fd);
             return false;
        }
    }

    // Set permissions to 0700 (owner read/write/execute only) using fchmod
    if (::fchmod(fd, S_IRUSR | S_IWUSR | S_IXUSR) != 0) {
        Logger::instance().error(QStringLiteral("Failed to set secure permissions on: ") + path);
        ::close(fd);
        return false;
    }

    ::close(fd);
    Logger::instance().info(QStringLiteral("Enforced secure permissions (0700, root:root) on: ") + path);
    return true;
}

bool SystemInterface::directoryExists(const QString& path) {
    return QDir(path).exists();
}

qint64 SystemInterface::getDirectorySize(const QString& path) {
    qint64 totalSize = 0;
    QDir dir(path);

    if (!dir.exists()) {
        return 0;
    }

    QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo& entry : entries) {
        if (entry.isFile()) {
            totalSize += entry.size();
        } else if (entry.isDir()) {
            totalSize += getDirectorySize(entry.absoluteFilePath());
        }
    }

    return totalSize;
}

qint64 SystemInterface::getAvailableSpace(const QString& path) {
    QStorageInfo storage(path);
    return storage.bytesAvailable();
}

bool SystemInterface::validatePath(const QString& path, const QString& allowedPrefix,
                                   bool logError) {
    // Check for path traversal sequences
    if (path.contains(QStringLiteral("../")) || path.contains(QStringLiteral("..\\"))) {
        if (logError)
            Logger::instance().error(QStringLiteral("SECURITY: Path traversal sequence detected: ") + path);
        return false;
    }

    // Get canonical path to resolve any symlinks or relative components
    QFileInfo fileInfo(path);
    QString canonicalPath = fileInfo.canonicalFilePath();

    // If file doesn't exist yet, get canonical path of parent directory
    if (canonicalPath.isEmpty()) {
        QDir parentDir = fileInfo.dir();
        QString canonicalParent = parentDir.canonicalPath();
        if (!canonicalParent.isEmpty()) {
            canonicalPath = canonicalParent + QStringLiteral("/") + fileInfo.fileName();
        } else {
            // If parent doesn't exist, use absolute path
            canonicalPath = fileInfo.absoluteFilePath();
        }
    }

    // Ensure path doesn't escape allowed directory
    if (!allowedPrefix.isEmpty() && !canonicalPath.startsWith(allowedPrefix)) {
        if (logError) {
            Logger::instance().error(QStringLiteral("SECURITY: Path escapes allowed directory: ") + path);
            Logger::instance().error(QStringLiteral("Canonical: ") + canonicalPath + QStringLiteral(", Allowed: ") + allowedPrefix);
        }
        return false;
    }

    return true;
}

bool SystemInterface::validateURL(const QString& url) {
    QUrl qurl(url);

    if (!qurl.isValid()) {
        Logger::instance().error(QStringLiteral("SECURITY: Invalid URL: ") + url);
        return false;
    }

    // Only allow HTTP and HTTPS protocols
    QString scheme = qurl.scheme().toLower();
    if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) {
        Logger::instance().error(QStringLiteral("SECURITY: Invalid URL scheme (only http/https allowed): ") + scheme);
        return false;
    }

    // Prevent access to localhost and internal networks (optional based on requirements)
    QString host = qurl.host().toLower();
    if (host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1") || host == QStringLiteral("::1") ||
        host.startsWith(QStringLiteral("192.168.")) || host.startsWith(QStringLiteral("10.")) ||
        host.startsWith(QStringLiteral("172.16.")) || host.startsWith(QStringLiteral("172.17.")) ||
        host.startsWith(QStringLiteral("172.18.")) || host.startsWith(QStringLiteral("172.19.")) ||
        host.startsWith(QStringLiteral("172.20.")) || host.startsWith(QStringLiteral("172.21.")) ||
        host.startsWith(QStringLiteral("172.22.")) || host.startsWith(QStringLiteral("172.23.")) ||
        host.startsWith(QStringLiteral("172.24.")) || host.startsWith(QStringLiteral("172.25.")) ||
        host.startsWith(QStringLiteral("172.26.")) || host.startsWith(QStringLiteral("172.27.")) ||
        host.startsWith(QStringLiteral("172.28.")) || host.startsWith(QStringLiteral("172.29.")) ||
        host.startsWith(QStringLiteral("172.30.")) || host.startsWith(QStringLiteral("172.31.")) ||
        host.startsWith(QStringLiteral("169.254."))) {
        Logger::instance().error(QStringLiteral("SECURITY: Internal network URL blocked: ") + url);
        return false;
    }

    return true;
}

QString SystemInterface::sanitizeVersionString(const QString& version) {
    // Only allow alphanumeric characters, dots, hyphens, and underscores
    QRegularExpression validChars(QStringLiteral("^[a-zA-Z0-9._-]+$"));

    if (!validChars.match(version).hasMatch()) {
        Logger::instance().error(QStringLiteral("SECURITY: Invalid version string contains disallowed characters: ") + version);
        return QString();
    }

    // Additional check: prevent excessive length
    if (version.length() > 64) {
        Logger::instance().error(QStringLiteral("SECURITY: Version string too long: ") + version);
        return QString();
    }

    return version;
}

} // namespace Nuts
