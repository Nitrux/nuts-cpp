// SPDX-License-Identifier: BSD-3-Clause
// Copyright 2026 Nitrux Latinoamericana S.C. <hello@nxos.org>
#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace NutsSelection {
inline bool starts(const std::string& value, const std::string& prefix)
{
    return value.compare(0, prefix.size(), prefix) == 0;
}
inline bool ends(const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}
inline std::string trim(const std::string& value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    return first == std::string::npos ? std::string() : value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}
inline std::string architecture(const std::string& cpu)
{
    if (cpu == "x86_64" || cpu == "amd64") return "amd64";
    if (cpu == "aarch64" || cpu == "arm64") return "arm64";
    return {};
}
inline bool zen4(const std::string& name)
{
    const auto position = name.find("-znver4");
    return position != std::string::npos && (position + 7 == name.size() || name[position + 7] == '-');
}
inline std::string kernelVariant(const std::string& arch, const std::string& release)
{
    return arch == "amd64" && zen4(release) ? "znver4" : "generic";
}
inline bool validTarget(const std::string& arch, const std::string& variant)
{
    return (arch == "amd64" && (variant == "generic" || variant == "znver4"))
        || (arch == "arm64" && variant == "generic");
}

using Metadata = std::map<std::string, std::string>;
inline bool metadataForArchitecture(const Metadata& raw, const std::string& arch, Metadata& selected, std::string& error)
{
    selected.clear();
    error.clear();
    if (arch != "amd64" && arch != "arm64") {
        error = "Unsupported update architecture";
        return false;
    }
    for (const auto& entry : raw)
        if (entry.first.find('/') == std::string::npos) selected[entry.first] = entry.second;
    const std::string prefix = arch + "/";
    for (const auto& entry : raw)
        if (starts(entry.first, prefix)) selected[entry.first.substr(prefix.size())] = entry.second;
    // Existing unsectioned metadata describes amd64. ARM64 artifacts must all
    // be declared explicitly in the signed architecture section.
    if (arch == "arm64") {
        for (const auto* key : {"OTAFILE", "OTABRANCH", "OTASUM", "OTASIZE", "DPKG_AI_URL", "DPKG_AI_SUM",
                                "VAR_LIB_URL", "VAR_LIB_SUM", "NUTS_CCU_URL", "NUTS_CCU_CHECKSUM"}) {
            const auto found = raw.find(prefix + key);
            if (found == raw.end() || trim(found->second).empty()) {
                error = "ARM64 updates are not configured: missing [arm64] " + std::string(key);
                return false;
            }
        }
        selected.erase("UPDATE_URL");
        selected.erase("UPDATE_CHECKSUM");
        for (const auto* key : {"UPDATE_URL", "UPDATE_CHECKSUM"}) {
            const auto found = raw.find(prefix + key);
            if (found != raw.end()) selected[key] = found->second;
        }
    }
    return true;
}

struct Package {
    std::string path;
    std::string name;
    std::string architecture;
    std::string depends;
};
inline bool readPackage(const std::string& path, const std::string& control, Package& package)
{
    Metadata fields;
    std::string key, line;
    std::istringstream stream(control);
    while (std::getline(stream, line)) {
        if (line.empty()) continue;
        if (line.front() == ' ' || line.front() == '\t') {
            if (key.empty()) return false;
            fields[key] += " " + trim(line);
            continue;
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) return false;
        key = line.substr(0, colon);
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char value) { return std::tolower(value); });
        fields[key] = trim(line.substr(colon + 1));
    }
    package = {path, fields["package"], fields["architecture"], fields["depends"]};
    return !package.name.empty() && !package.architecture.empty();
}
inline std::vector<std::string> dependencies(const std::string& value)
{
    std::vector<std::string> result;
    std::string item;
    std::istringstream stream(value);
    while (std::getline(stream, item, ',')) {
        std::istringstream alternatives(item);
        while (std::getline(alternatives, item, '|')) {
            item = trim(item);
            result.push_back(item.substr(0, item.find_first_of(" :([")));
        }
    }
    return result;
}
inline std::string imageRelease(const std::string& name)
{
    const std::string prefix = "linux-image-";
    if (!starts(name, prefix) || ends(name, "-dbg")) return {};
    const std::string release = name.substr(prefix.size());
    return !release.empty() && std::isdigit(static_cast<unsigned char>(release.front())) ? release : std::string();
}
inline bool modulePackage(const std::string& name) { return starts(name, "linux-modules-nvidia-"); }
inline bool providerPackage(const std::string& name)
{
    return starts(name, "nvidia-open-kernel-module-") || starts(name, "nvidia-kernel-module-");
}
inline bool kernelPackage(const std::string& name)
{
    return starts(name, "linux-image-") || starts(name, "linux-headers-")
        || starts(name, "linux-modules-") || starts(name, "linux-nitrux-");
}
inline bool compatible(const Package& package, const std::string& arch)
{
    for (const auto& native : {std::string("amd64"), std::string("arm64")}) {
        for (const auto* prefix : {"linux-nitrux-", "linux-image-", "linux-headers-"}) {
            const std::string meta = prefix + native;
            if ((package.name == meta || starts(package.name, meta + "-")) && arch != native) return false;
        }
    }
    return package.architecture == arch || package.architecture == "all";
}
inline bool matchesVariant(const std::string& name, const std::string& variant)
{
    return zen4(name) == (variant == "znver4");
}
struct Selection {
    std::vector<Package> packages;
    std::string error;
};
inline Selection selectPackages(const std::vector<Package>& input, const std::string& arch,
                                const std::string& variant, const std::string& runningRelease, bool nvidia)
{
    Selection result;
    if (!validTarget(arch, variant)) {
        result.error = "Unsupported architecture or kernel variant";
        return result;
    }
    std::set<std::string> releases;
    bool hasImages = false, hasNvidiaModules = false;
    for (const auto& package : input) {
        const auto release = imageRelease(package.name);
        hasImages = hasImages || !release.empty();
        hasNvidiaModules = hasNvidiaModules || modulePackage(package.name);
        if (!release.empty() && compatible(package, arch) && matchesVariant(package.name, variant))
            releases.insert(release);
    }
    if (hasImages && releases.empty()) {
        result.error = "The OTA payload has no kernel image for " + arch + "/" + variant;
        return result;
    }
    const auto targetReleases = releases.empty() ? std::set<std::string>{runningRelease} : releases;
    std::set<std::string> moduleNames, coveredReleases;
    for (const auto& package : input) {
        if (!nvidia || !compatible(package, arch) || !modulePackage(package.name)) continue;
        for (const auto& dependency : dependencies(package.depends)) {
            const auto release = imageRelease(dependency);
            if (!release.empty() && targetReleases.count(release)) {
                moduleNames.insert(package.name);
                coveredReleases.insert(release);
            }
        }
    }
    if (nvidia && (hasImages || hasNvidiaModules)) {
        for (const auto& release : targetReleases) {
            if (!coveredReleases.count(release)) {
                result.error = "The OTA payload is missing matching NVIDIA modules for " + release;
                return result;
            }
        }
    }
    for (const auto& package : input) {
        if (!compatible(package, arch)) continue;
        if (modulePackage(package.name)) {
            if (!moduleNames.count(package.name)) continue;
        } else if (providerPackage(package.name)) {
            bool matches = false;
            for (const auto& dependency : dependencies(package.depends))
                matches = matches || moduleNames.count(dependency);
            if (!nvidia || !matches) continue;
        } else if (kernelPackage(package.name)) {
            if (!(package.architecture == "all" && ends(package.name, "-common"))
                && !matchesVariant(package.name, variant)) continue;
        }
        result.packages.push_back(package);
    }
    if (!input.empty() && result.packages.empty())
        result.error = "The OTA payload contains no compatible packages";
    return result;
}

inline bool executableMatches(const std::string& header, const std::string& arch, bool allowScript)
{
    if (starts(header, "#!")) return allowScript;
    if (header.size() < 20 || header.compare(0, 4, "\x7f" "ELF") != 0
        || static_cast<unsigned char>(header[4]) != 2 || static_cast<unsigned char>(header[5]) != 1) return false;
    const unsigned machine = static_cast<unsigned char>(header[18])
        | (static_cast<unsigned char>(header[19]) << 8);
    return (arch == "amd64" && machine == 62) || (arch == "arm64" && machine == 183);
}
} // namespace NutsSelection
