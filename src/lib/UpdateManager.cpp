// SPDX-License-Identifier: BSD-3-Clause
// Copyright 2026 Nitrux Latinoamericana S.C. <hello@nxos.org>

#include "nuts/UpdateManager.h"
#include "nuts/Logger.h"
#include "nuts/Config.h"
#include "../common/UpdateSelection.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSysInfo>
#include <QUrl>
#include <algorithm>
#include <climits>

namespace Nuts {

UpdateManager::UpdateManager(SystemInterface* sysInterface, QObject* parent)
    : QObject(parent)
    , m_sysInterface(sysInterface) {
}

bool UpdateManager::downloadQueryFile(const QString& branch) {
    QString failure;
    return downloadQueryFile(branch, failure);
}

bool UpdateManager::downloadQueryFile(const QString& /*branch*/, QString& failure) {
    failure.clear();
    QString url = Config::instance().queryFileUrl();
    QString sigUrl = url  + QStringLiteral(".sig");

    QString workDir = Config::instance().workDir();
    QString destination = workDir  + QStringLiteral("/nuts-cpp-query.info");
    QString sigDestination = workDir  + QStringLiteral("/nuts-cpp-query.info.sig");

    // Ensure secure work directory exists
    if (!m_sysInterface->directoryExists(workDir)) {
        if (!m_sysInterface->createSecureDirectory(workDir)) {
            failure = QStringLiteral("Failed to create the update cache directory");
            Logger::instance().error("Failed to create secure work directory");
            return false;
        }
    }

    // Remove files atomically (avoid TOCTOU)
    QFile::remove(destination);
    QFile::remove(sigDestination);

    if (!m_sysInterface->downloadFile(url, destination)) {
        failure = QStringLiteral("Failed to download update information");
        Logger::instance().error("Failed to download nuts-cpp-query.info");
        return false;
    }

    Logger::instance().info("Downloading signature file...");
    if (!m_sysInterface->downloadFile(sigUrl, sigDestination)) {
        failure = QStringLiteral("Failed to download the update signature");
        Logger::instance().error("Failed to download signature file. Security policy requires a valid signature.");
        QFile::remove(destination);
        return false;
    }

    Logger::instance().info("Verifying nuts-cpp-query.info signature...");
    if (!m_sysInterface->verifyGPGSignature(destination, sigDestination, failure)) {
        Logger::instance().error("CRITICAL: Signature verification failed for nuts-cpp-query.info!");
        QFile::remove(destination);
        QFile::remove(sigDestination);
        return false;
    }

    Logger::instance().success("Signature verified. Trusted metadata loaded.");
    if (!parseQueryFile(destination)) {
        failure = QStringLiteral("Failed to parse update information");
        return false;
    }
    return true;
}

bool UpdateManager::parseQueryFile(const QString& filePath) {
    QSettings settings(filePath, QSettings::IniFormat);

    if (settings.status() != QSettings::NoError) {
        Logger::instance().error("Failed to parse nuts-cpp-query.info");
        return false;
    }

    m_queryData.clear();
    m_mirrorList.clear();
    m_otaSize = 0;
    m_minTarget.clear();
    m_otaFile.clear();
    m_otaBranch.clear();
    m_updateUrl.clear();
    m_updateChecksum.clear();
    m_otaChecksum.clear();
    m_architecture = QString::fromStdString(NutsSelection::architecture(QSysInfo::currentCpuArchitecture().toStdString()));
    NutsSelection::Metadata raw, selected;
    for (const QString& key : settings.allKeys())
        raw[key.toStdString()] = settings.value(key).toString().toStdString();
    std::string selectionError;
    if (!NutsSelection::metadataForArchitecture(raw, m_architecture.toStdString(), selected, selectionError)) {
        Logger::instance().error(QString::fromStdString(selectionError));
        return false;
    }

    // Collect raw mirror base URLs keyed by MIRROR{n}; assembled after
    // OTAFILE and OTABRANCH are known.
    QStringList mirrorBases;

    for (const auto& entry : selected) {
        const QString key = QString::fromStdString(entry.first);
        const QString value = QString::fromStdString(entry.second);
        m_queryData[key] = value;

        if (key == QStringLiteral("MINTARGET")) {
            m_minTarget = value;
        } else if (key == QStringLiteral("OTAFILE")) {
            m_otaFile = value.trimmed();
        } else if (key == QStringLiteral("OTABRANCH")) {
            m_otaBranch = value.trimmed();
        } else if (key == QStringLiteral("UPDATE_URL")) {
            m_updateUrl = value;
        } else if (key == QStringLiteral("UPDATE_CHECKSUM")) {
            m_updateChecksum = value;
        } else if (key == QStringLiteral("OTASIZE")) {
            bool ok = false;
            qint64 parsedSize = value.trimmed().toLongLong(&ok);
            if (ok && parsedSize > 0) {
                m_otaSize = parsedSize;
            } else if (!value.trimmed().isEmpty()) {
                Logger::instance().warning(QStringLiteral("Invalid OTASIZE value in query file: ") + value);
            }
        } else if (key.startsWith(QStringLiteral("MIRROR"))) {
            QString base = value.trimmed();
            if (!base.isEmpty())
                mirrorBases.append(base);
        }
    }

    // Validate required fields before assembling URLs
    if (m_otaFile.isEmpty()) {
        Logger::instance().error("Query file missing required field: OTAFILE");
        return false;
    }
    if (m_otaBranch.isEmpty()) {
        Logger::instance().error("Query file missing required field: OTABRANCH");
        return false;
    }

    // Assemble full mirror URLs: base + OTABRANCH + QStringLiteral("/") + OTAFILE
    for (const QString& base : mirrorBases) {
        QString normalised = base.endsWith(QStringLiteral("/")) ? base : base + QStringLiteral("/");
        QString url = normalised + m_otaBranch + QStringLiteral("/") + m_otaFile;
        if (!m_mirrorList.contains(url))
            m_mirrorList.append(url);
    }

    // Fallback: if no mirrors specified, use UPDATE_URL as single mirror
    if (m_mirrorList.isEmpty() && !m_updateUrl.isEmpty()) {
        m_mirrorList.append(m_updateUrl);
    }

    if (m_minTarget.isEmpty() || m_mirrorList.isEmpty()) {
        Logger::instance().error("Query file missing required fields (MINTARGET or mirrors)");
        return false;
    }

    m_otaChecksum = m_queryData.value(QStringLiteral("OTASUM"));
    if (m_otaChecksum.isEmpty()) {
        m_otaChecksum = m_updateChecksum;
    }

    // Ensure external tool checksums are present
    if (m_queryData.value(QStringLiteral("DPKG_AI_SUM")).isEmpty()) {
        Logger::instance().error("CRITICAL: DPKG_AI_SUM missing from metadata. Cannot verify update tools.");
        return false;
    }

    if (m_queryData.value(QStringLiteral("VAR_LIB_SUM")).isEmpty()) {
        Logger::instance().error("CRITICAL: VAR_LIB_SUM missing from metadata. Cannot verify package database.");
        return false;
    }

    if (m_queryData.value(QStringLiteral("NUTS_CCU_CHECKSUM")).isEmpty()) {
        Logger::instance().error("CRITICAL: NUTS_CCU_CHECKSUM missing - refusing to proceed");
        return false;
    }

    Logger::instance().info("Query file parsed successfully");
    return true;
}

bool UpdateManager::isUpdateAvailable(const QString& currentVersion) {
    if (m_minTarget.isEmpty()) return false;

    // Check if an update was recently applied but system hasn't rebooted yet.
    // This prevents re-running the update process when /etc/lsb-release hasn't
    // been updated on the read-only root filesystem.
    const QString rebootMarkerPath = QStringLiteral("/var/run/nuts-cpp-pending-reboot");
    QFile rebootMarkerFile(rebootMarkerPath);
    if (rebootMarkerFile.exists() && rebootMarkerFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QString appliedVersion = QString::fromUtf8(rebootMarkerFile.readAll()).trimmed();
        rebootMarkerFile.close();

        // If the marker indicates we've already applied this target version,
        // don't show the update as available (reboot pending)
        if (!appliedVersion.isEmpty() && appliedVersion == m_minTarget) {
            Logger::instance().info(QStringLiteral("Update to version ") + m_minTarget  + QStringLiteral(" already applied. Reboot required to complete."));
            return false;
        }
    }

    // Update is available if current version is LESS THAN target
    // If currentVersion < MINTARGET → update available
    // If currentVersion >= MINTARGET → already updated or newer
    return (compareVersions(currentVersion, m_minTarget) < 0);
}

int UpdateManager::compareVersions(const QString& version1, const QString& version2) {
    // Parse version strings (e.g., "6.0.0", "6.0.1", "6.0.0 build.060126")
    // Returns: -1 if v1 < v2, 0 if v1 == v2, 1 if v1 > v2

    // Extract numeric part before any space (ignore build metadata)
    QString v1 = version1.split(QStringLiteral(" ")).first();
    QString v2 = version2.split(QStringLiteral(" ")).first();

    // Split by dots
    QStringList parts1 = v1.split(QStringLiteral("."));
    QStringList parts2 = v2.split(QStringLiteral("."));

    // Pad to same length
    int maxLen = qMax(parts1.size(), parts2.size());
    while (parts1.size() < maxLen) parts1.append(QStringLiteral("0"));
    while (parts2.size() < maxLen) parts2.append(QStringLiteral("0"));

    // Compare each component numerically
    for (int i = 0; i < maxLen; ++i) {
        bool ok1, ok2;
        int num1 = parts1[i].toInt(&ok1);
        int num2 = parts2[i].toInt(&ok2);

        // If parsing fails, fall back to string comparison
        if (!ok1 || !ok2) {
            int cmp = QString::compare(parts1[i], parts2[i]);
            if (cmp != 0) return (cmp < 0) ? -1 : 1;
            continue;
        }

        if (num1 < num2) return -1;
        if (num1 > num2) return 1;
    }

    return 0; // versions are equal
}

// -----------------
// Core Update Logic
// -----------------

bool UpdateManager::applyUpdate() {
    Logger::instance().info("=== Starting System Update Process ===");

    // File paths used throughout this function
    const QString lockPath = QStringLiteral("/var/run/nuts-cpp.lock");
    const QString rebootMarkerPath = QStringLiteral("/var/run/nuts-cpp-pending-reboot");

    // Acquire lock file to prevent concurrent update runs.
    QFile lockFile(lockPath);
    if (lockFile.exists()) {
        Logger::instance().error(QStringLiteral("Another instance of nuts-cpp is already running (") + lockPath  + QStringLiteral(")"));
        return false;
    }
    if (!lockFile.open(QIODevice::WriteOnly)) {
        Logger::instance().error(QStringLiteral("Failed to create lock file: ") + lockPath);
        return false;
    }
    lockFile.close();

    // Clear any existing reboot marker from a previous update.
    // This allows applying a newer update if one becomes available.
    if (QFile::exists(rebootMarkerPath)) {
        QFile::remove(rebootMarkerPath);
        Logger::instance().info("Cleared previous reboot marker");
    }

    // --- PRE-CHROOT PHASE (runs on host) ---

    Q_EMIT updateProgress(5, QStringLiteral("Checking disk space"));
    Logger::instance().info("--- Step: Checking disk space ---");
    if (!checkDiskSpace()) {
        Logger::instance().error("Insufficient disk space for update");
        QFile::remove(lockPath);
        return false;
    }

    // --- PARTITION SAFETY CHECKS ---
    // These three checks prevent common catastrophic errors during updates:
    // 1. XFS filesystem verification (xfsrestore requires XFS root)
    // 2. Duplicate label detection (prevent updating wrong drive)
    // 3. Pre-mount cleanup (handle stale mounts from interrupted operations)

    Q_EMIT updateProgress(6, QStringLiteral("Verifying system partitions"));
    Logger::instance().info("--- Step: Verifying system partitions ---");

    // Safety check 1: Verify root partition filesystem type
    Logger::instance().info("Searching for NX_ROOT partition");
    QString output, error;
    if (!m_sysInterface->executeCommand(QStringLiteral("/usr/sbin/findfs"), QStringList{QStringLiteral("LABEL=NX_ROOT")}, output, error)) {
        Logger::instance().error("Failed to find NX_ROOT partition");
        Logger::instance().error(QStringLiteral("findfs error: ") + error);
        QFile::remove(lockPath);
        return false;
    }
    QString rootPartition = output.trimmed();
    Logger::instance().info(QStringLiteral("Found NX_ROOT: ") + rootPartition);

    Logger::instance().info("Verifying NX_ROOT filesystem type");
    if (!m_sysInterface->executeCommand(QStringLiteral("/usr/sbin/blkid"), QStringList{QStringLiteral("-o"), QStringLiteral("value"), QStringLiteral("-s"), QStringLiteral("TYPE"), rootPartition}, output, error)) {
        Logger::instance().error("Failed to determine filesystem type of NX_ROOT");
        Logger::instance().error(QStringLiteral("blkid error: ") + error);
        QFile::remove(lockPath);
        return false;
    }
    QString rootFilesystem = output.trimmed();
    Logger::instance().info(QStringLiteral("NX_ROOT filesystem: ") + rootFilesystem);

    if (rootFilesystem != QStringLiteral("xfs")) {
        Logger::instance().error(QStringLiteral("The filesystem of NX_ROOT is ") + rootFilesystem  + QStringLiteral(", not XFS"));
        Logger::instance().error("The backup/restore system requires an XFS root partition");
        QFile::remove(lockPath);
        return false;
    }
    Logger::instance().success("Filesystem type verified: XFS");

    // Safety check 2: Check for duplicate NX_ROOT labels
    Logger::instance().info("Checking for duplicate NX_ROOT labels");
    if (!m_sysInterface->executeCommand(QStringLiteral("/usr/sbin/blkid"), QStringList{QStringLiteral("-o"), QStringLiteral("device"), QStringLiteral("-t"), QStringLiteral("LABEL=NX_ROOT")}, output, error)) {
        Logger::instance().warning(QStringLiteral("Failed to enumerate NX_ROOT labels (blkid error: ") + error  + QStringLiteral("), proceeding with caution"));
    } else {
        QStringList devices = output.trimmed().split(QStringLiteral("\n"), Qt::SkipEmptyParts);
        int labelCount = devices.size();
        Logger::instance().info(QStringLiteral("Found %1 device(s) with NX_ROOT label").arg(labelCount));

        if (labelCount > 1) {
            QString deviceList = devices.join(QStringLiteral(", "));
            Logger::instance().error("CRITICAL: Duplicate NX_ROOT partition labels detected!");
            Logger::instance().error(QStringLiteral("We found ") + QString::number(labelCount) +
                                    QStringLiteral(" devices with the label 'NX_ROOT': ") + deviceList);
            Logger::instance().error("Please disconnect the external/secondary drive before updating");
            QFile::remove(lockPath);
            return false;
        }
    }
    Logger::instance().success("No duplicate labels detected");

    // Safety check 3: Verify NX_HOME and NX_VAR_LIB exist and check for stale mounts
    // The agent will mount these inside the chroot, but we verify them on the host first.
    Logger::instance().info("Verifying NX_HOME partition exists");
    if (!m_sysInterface->executeCommand(QStringLiteral("/usr/sbin/findfs"), QStringList{QStringLiteral("LABEL=NX_HOME")}, output, error)) {
        Logger::instance().error("Failed to find NX_HOME partition");
        Logger::instance().error(QStringLiteral("findfs error: ") + error);
        QFile::remove(lockPath);
        return false;
    }
    Logger::instance().info(QStringLiteral("Found NX_HOME: ") + output.trimmed());

    Logger::instance().info("Verifying NX_VAR_LIB partition exists");
    if (!m_sysInterface->executeCommand(QStringLiteral("/usr/sbin/findfs"), QStringList{QStringLiteral("LABEL=NX_VAR_LIB")}, output, error)) {
        Logger::instance().error("Failed to find NX_VAR_LIB partition");
        Logger::instance().error(QStringLiteral("findfs error: ") + error);
        QFile::remove(lockPath);
        return false;
    }
    Logger::instance().info(QStringLiteral("Found NX_VAR_LIB: ") + output.trimmed());

    Logger::instance().success("All partition safety checks passed");

    const QString kernelRelease = QSysInfo::kernelVersion();
    const QString kernelVariant = QString::fromStdString(
        NutsSelection::kernelVariant(m_architecture.toStdString(), kernelRelease.toStdString()));
    if (!NutsSelection::validTarget(m_architecture.toStdString(), kernelVariant.toStdString())) {
        Logger::instance().error("Unsupported update architecture or kernel variant.");
        QFile::remove(lockPath);
        return false;
    }
    Logger::instance().info(QStringLiteral("Preserving kernel target %1/%2 (%3)")
        .arg(m_architecture, kernelVariant, kernelRelease));

    // Detect NVIDIA on the HOST before entering the chroot.
    // The chroot lower layer is a snapshot of the read-only root; it cannot
    // reliably access host kernel state such as /proc/driver/nvidia after
    // session boundaries.  The result is passed to the agent via the param file.
    bool hasNvidia = QDir(QStringLiteral("/proc/driver/nvidia")).exists();
    if (!hasNvidia) {
        QString out, err;
        m_sysInterface->executeCommand(QStringLiteral("/usr/bin/lspci"), QStringList{}, out, err);
        if (out.contains(QStringLiteral("NVIDIA"), Qt::CaseInsensitive))
            hasNvidia = true;
    }
    Logger::instance().info(QStringLiteral("NVIDIA hardware detected on host: %1")
                            .arg(hasNvidia ? QStringLiteral("yes") : QStringLiteral("no")));

    // The EFI System Partition is mounted on the host but is outside the
    // chroot root.  Pass its device to nuts-agent so it can mount the same
    // partition at /boot/efi inside the update environment.
    QString efiDevice;
    QString efiError;
    if (m_sysInterface->executeCommand(
            QStringLiteral("/usr/bin/findmnt"),
            QStringList{QStringLiteral("-n"), QStringLiteral("-o"), QStringLiteral("SOURCE"),
                        QStringLiteral("--target"), QStringLiteral("/boot/efi")},
            efiDevice, efiError)) {
        efiDevice = efiDevice.trimmed();
        Logger::instance().info(QStringLiteral("EFI device on host: ") + efiDevice);
    } else {
        Logger::instance().debug("EFI partition is not mounted on the host; the agent will use the target fstab entry.");
    }

    // Write the parameter file that nuts-agent reads when it starts.
    //
    // Path constraints: the file must be visible inside overlayroot-chroot,
    // which only bind-mounts /proc, /run, and /sys from the host into the
    // chroot at /media/root-ro/{proc,run,sys}.  /var/cache (workDir) lives on
    // the overlay tmpfs upperdir and is NOT visible inside the chroot.
    // /run IS bind-mounted, so /run/nuts-agent-params.ini is reachable from
    // both the host (writer) and the agent (reader).
    Q_EMIT updateProgress(7, QStringLiteral("Preparing agent parameters"));
    const QString paramFile = QStringLiteral("/run/nuts-agent-params.ini");
    QFile::remove(paramFile);  // Remove any stale file from a previous run.

    if (!writeAgentParams(paramFile, hasNvidia, efiDevice, kernelVariant, kernelRelease)) {
        Logger::instance().error("Failed to write agent parameter file");
        QFile::remove(lockPath);
        return false;
    }

    // --- SINGLE CHROOT CALL ---
    // Everything from partition mounting through dpkg configuration and
    // cleanup runs inside one persistent nuts-agent process.  Mounts created
    // by the agent remain alive for its entire lifetime — this is the fix
    // for the "session amnesia" problem.
    Q_EMIT updateProgress(10, QStringLiteral("Entering update environment"));
    Logger::instance().info("--- Launching nuts-agent in chroot (single session) ---");

    QString agentOutput, agentError;
    bool agentOk = m_sysInterface->executeInOverlayAgent(
        QStringList{QStringLiteral("/usr/sbin/nuts-agent"), paramFile},
        agentOutput,
        agentError,
        7200000,
        [this](const QString& line) { relayAgentProgress(line); });

    // Parse the agent's structured output and relay progress/log lines.  The
    // chroot helper does not reliably propagate the agent's exit status, so
    // require an explicit successful result from the agent as well.
    const bool agentReportedSuccess = parseAndRelayAgentOutput(agentOutput, false);

    // Clean up the parameter file regardless of outcome.
    QFile::remove(paramFile);

    if (!agentOk || !agentReportedSuccess) {
        if (!agentOk)
            Logger::instance().error("nuts-agent exited with failure");
        else
            Logger::instance().error("nuts-agent did not report successful completion");
        if (!agentError.trimmed().isEmpty())
            Logger::instance().error(QStringLiteral("Agent stderr: ") + agentError.trimmed());
        QFile::remove(lockPath);
        return false;
    }

    QFile::remove(lockPath);

    // Create a marker file to track that this update has been applied.
    // This prevents re-running the update when /etc/lsb-release hasn't been
    // updated yet (because the root filesystem is read-only until reboot).
    QFile rebootMarkerFile(rebootMarkerPath);
    if (rebootMarkerFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        rebootMarkerFile.write(m_minTarget.toUtf8());
        rebootMarkerFile.close();
        Logger::instance().info(QStringLiteral("Created reboot marker for version: ") + m_minTarget);
    } else {
        Logger::instance().warning("Failed to create reboot marker file (non-critical)");
    }

    Q_EMIT updateProgress(100, QStringLiteral("Update completed successfully"));
    Logger::instance().success("=== System updated successfully. Please reboot. ===");
    return true;
}

// ----------------------
// Helper Implementations
// ----------------------

bool UpdateManager::writeAgentParams(const QString& filePath, bool hasNvidia, const QString& efiDevice,
                                     const QString& kernelVariant, const QString& kernelRelease) const {
    // Build the URLs that the agent needs.
    QString varLibUrl = m_queryData.value(QStringLiteral("VAR_LIB_URL"));
    if (varLibUrl.isEmpty() && m_architecture == QStringLiteral("amd64"))
        varLibUrl = QStringLiteral("https://raw.githubusercontent.com/Nitrux/storage/master/Other/var-lib-dpkg-%1.tar.xz").arg(m_minTarget);

    QString dpkgAiUrl = m_queryData.value(QStringLiteral("DPKG_AI_URL"));
    if (dpkgAiUrl.isEmpty() && m_architecture == QStringLiteral("amd64"))
        dpkgAiUrl = QStringLiteral("https://raw.githubusercontent.com/Nitrux/storage/master/Other/AppImages/dpkg-1.22.21-x86_64.AppImage");

    QString baseUrl = Config::instance().componentBaseUrl();
    if (!baseUrl.endsWith(QStringLiteral("/")))
        baseUrl += QStringLiteral("/");
    QString ccuUrl = m_queryData.value(QStringLiteral("NUTS_CCU_URL"));
    if (ccuUrl.isEmpty() && m_architecture == QStringLiteral("amd64"))
        ccuUrl = baseUrl + QStringLiteral("nuts-cpp-ccu");
    if (dpkgAiUrl.isEmpty() || varLibUrl.isEmpty() || ccuUrl.isEmpty()) {
        Logger::instance().error("Architecture-specific update artifact URLs are missing.");
        return false;
    }

    QSettings s(filePath, QSettings::IniFormat);
    s.beginGroup(QStringLiteral("Agent"));
    s.setValue(QStringLiteral("MINTARGET"),           m_minTarget);
    s.setValue(QStringLiteral("OTA_CHECKSUM"),        m_otaChecksum);
    s.setValue(QStringLiteral("DPKG_AI_URL"),         dpkgAiUrl);
    s.setValue(QStringLiteral("DPKG_AI_SUM"),         m_queryData.value(QStringLiteral("DPKG_AI_SUM")));
    s.setValue(QStringLiteral("VAR_LIB_URL"),         varLibUrl);
    s.setValue(QStringLiteral("VAR_LIB_SUM"),         m_queryData.value(QStringLiteral("VAR_LIB_SUM")));
    s.setValue(QStringLiteral("NUTS_CCU_URL"),        ccuUrl);
    s.setValue(QStringLiteral("NUTS_CCU_CHECKSUM"),   m_queryData.value(QStringLiteral("NUTS_CCU_CHECKSUM")));
    s.setValue(QStringLiteral("DOWNLOAD_DIR"),        Config::instance().downloadDir());
    s.setValue(QStringLiteral("SQUASHFS_DIR"),        Config::instance().squashfsDir());
    s.setValue(QStringLiteral("EFI_DEVICE"),          efiDevice);
    s.setValue(QStringLiteral("HAS_NVIDIA"),          hasNvidia);
    s.setValue(QStringLiteral("ARCHITECTURE"),        m_architecture);
    s.setValue(QStringLiteral("KERNEL_VARIANT"),      kernelVariant);
    s.setValue(QStringLiteral("KERNEL_RELEASE"),      kernelRelease);
    // Mirrors are pipe-delimited in a single value to keep the INI format simple.
    s.setValue(QStringLiteral("MIRRORS"),             m_mirrorList.join(QStringLiteral("|")));
    s.endGroup();
    s.sync();

    if (s.status() != QSettings::NoError) {
        Logger::instance().error(QStringLiteral("Failed to write agent parameter file: ") + filePath);
        return false;
    }

    // Restrict access to root only (mode 0600).
    QFile f(filePath);
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);

    Logger::instance().info(QStringLiteral("Agent parameter file written: ") + filePath);
    return true;
}

void UpdateManager::relayAgentProgress(const QString& line) {
    static const QString progressPrefix = QStringLiteral("[NUTS-AGENT] PROGRESS: ");
    if (!line.startsWith(progressPrefix))
        return;

    QString rest = line.mid(progressPrefix.length()).trimmed();
    int spaceIdx = rest.indexOf(QChar(u' '));
    if (spaceIdx <= 0)
        return;

    bool ok = false;
    int pct = rest.left(spaceIdx).toInt(&ok);
    if (ok)
        Q_EMIT updateProgress(pct, rest.mid(spaceIdx + 1));
}

bool UpdateManager::parseAndRelayAgentOutput(const QString& output, bool relayProgress) {
    // The agent writes structured lines to stdout:
    //   [NUTS-AGENT] PROGRESS: <pct> <message>
    //   [NUTS-AGENT] INFO: <message>
    //   [NUTS-AGENT] SUCCESS: <message>
    //   [NUTS-AGENT] WARNING: <message>
    //   [NUTS-AGENT] ERROR: <message>
    //   [NUTS-AGENT] DEBUG: <message>
    //   [NUTS-AGENT] RESULT: SUCCESS 0
    //   [NUTS-AGENT] RESULT: FAILURE <code>

    static const QString progressPrefix = QStringLiteral("[NUTS-AGENT] PROGRESS: ");
    static const QString resultPrefix = QStringLiteral("[NUTS-AGENT] RESULT: ");
    bool resultSeen = false;
    bool resultSucceeded = false;

    for (const QString& line : output.split(QStringLiteral("\n"), Qt::SkipEmptyParts)) {
        if (line.startsWith(progressPrefix)) {
            if (relayProgress)
                relayAgentProgress(line);
        } else if (line.startsWith(resultPrefix)) {
            resultSeen = true;
            resultSucceeded = line.mid(resultPrefix.length()).trimmed() == QStringLiteral("SUCCESS 0");
            Logger::instance().info(QStringLiteral("Agent: ") + line);
        } else if (line.contains(QStringLiteral("[NUTS-AGENT]"))) {
            // Forward all other agent log lines verbatim.
            Logger::instance().info(QStringLiteral("Agent: ") + line);
        }
    }

    return resultSeen && resultSucceeded;
}

bool UpdateManager::downloadUpdateArchive(const QString& url, const QString& destination) {
    return m_sysInterface->downloadFile(url, destination);
}

bool UpdateManager::verifyUpdateArchive(const QString& filePath, const QString& expectedChecksum) {
    return m_sysInterface->verifyChecksum(filePath, expectedChecksum);
}

bool UpdateManager::checkDiskSpace() {
    // Check space on /home for OTA download.
    // downloadDir (/home/.nuts/downloads) may not exist yet — it is created
    // inside the chroot later.  Walk up to the nearest existing ancestor so
    // QStorageInfo can resolve the correct mount point.
    QString downloadDir = Config::instance().downloadDir();
    {
        QDir d(downloadDir);
        while (!d.exists() && !d.isRoot())
            d.cdUp();
        downloadDir = d.absolutePath();
    }
    qint64 availableHome = m_sysInterface->getAvailableSpace(downloadDir);

    // Estimate needed space: OTA size (from metadata) + 20% buffer
    qint64 estimatedOtaSize = 2LL * 1024 * 1024 * 1024; // Default 2GB if not known

    // Try to get actual size from the archive URLs if available.
    for (const QString& archiveUrl : getArchiveUrls()) {
        qint64 remoteSize = m_sysInterface->getRemoteFileSize(archiveUrl);
        if (remoteSize > 0) {
            estimatedOtaSize = remoteSize;
            break;
        }
    }

    // Check for integer overflow in size calculation
    qint64 buffer = estimatedOtaSize / 5;
    qint64 requiredHome;

    // Check if addition would overflow
    if (estimatedOtaSize > 0 && buffer > (LLONG_MAX - estimatedOtaSize)) {
        Logger::instance().error("SECURITY: Integer overflow detected in disk space calculation");
        return false;
    }

    requiredHome = estimatedOtaSize + buffer; // +20% buffer

    if (availableHome < requiredHome) {
        Logger::instance().error(
            QStringLiteral("Insufficient space on %1. Required: %2 GB, Available: %3 GB")
            .arg(downloadDir)
            .arg(requiredHome / (1024.0 * 1024 * 1024), 0, 'f', 2)
            .arg(availableHome / (1024.0 * 1024 * 1024), 0, 'f', 2));
        return false;
    }

    // Check space on root for unpacking (need at least 1GB free after update)
    qint64 availableRoot = m_sysInterface->getAvailableSpace(QStringLiteral("/"));
    qint64 requiredRoot = 1LL * 1024 * 1024 * 1024; // 1GB minimum

    if (availableRoot < requiredRoot) {
        Logger::instance().error(QStringLiteral("Insufficient space on root partition. Required: %1 GB, Available: %2 GB")
                                .arg(requiredRoot / (1024.0 * 1024 * 1024), 0, 'f', 2)
                                .arg(availableRoot / (1024.0 * 1024 * 1024), 0, 'f', 2));
        return false;
    }

    Logger::instance().info(QStringLiteral("Disk space check passed. Home: %1 GB free, Root: %2 GB free")
                           .arg(availableHome / (1024.0 * 1024 * 1024), 0, 'f', 2)
                           .arg(availableRoot / (1024.0 * 1024 * 1024), 0, 'f', 2));

    return true;
}

} // namespace Nuts
