// SPDX-License-Identifier: BSD-3-Clause
// Copyright 2026 Nitrux Latinoamericana S.C. <hello@nxos.org>
#include "UpdateSelection.h"

#include <iostream>
#include <cstdlib>

namespace {
int checks = 0;
void require(bool value, const std::string& message)
{
    ++checks;
    if (!value) {
        std::cerr << "NUTS update selection: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}
NutsSelection::Package package(const std::string& name, const std::string& arch = "amd64", const std::string& depends = {})
{
    return {name + "_" + arch + ".deb", name, arch, depends};
}
bool includes(const NutsSelection::Selection& selected, const std::string& name, const std::string& arch = "amd64")
{
    return std::any_of(selected.packages.begin(), selected.packages.end(), [&](const auto& item) {
        return item.name == name && item.architecture == arch;
    });
}
const std::string generic = "7.3.5-nitrux";
const std::string optimized = generic + "-znver4";
const std::string genericModule = "linux-modules-nvidia-open-620-" + generic;
const std::string optimizedModule = "linux-modules-nvidia-open-620-" + optimized;
std::vector<NutsSelection::Package> payload()
{
    return {
        package("linux-image-" + generic), package("linux-headers-" + generic),
        package("linux-image-" + optimized), package("linux-headers-" + optimized),
        package("linux-nitrux-amd64"), package("linux-nitrux-amd64-znver4"),
        package(genericModule, "amd64", "linux-image-" + generic + ", linux-headers-" + generic),
        package(optimizedModule, "amd64", "linux-image-" + optimized + ", linux-headers-" + optimized),
        package("nvidia-open-kernel-module-620", "amd64", genericModule + " (= 620.85.02-101nitrux3)"),
        package("libnvidia-glcore-620"), package("libcuda1-620", "i386"), package("shared-data", "all"),
        package("linux-image-" + generic, "arm64"), package("linux-headers-" + generic, "arm64"),
        package("linux-nitrux-arm64", "all"), package("arm-tool", "arm64")
    };
}
void targets()
{
    using namespace NutsSelection;
    require(architecture("x86_64") == "amd64", "normalize x86_64");
    require(architecture("aarch64") == "arm64", "normalize aarch64");
    require(architecture("arm64") == "arm64", "normalize arm64");
    require(architecture("riscv64").empty(), "reject unplanned architecture");
    require(kernelVariant("amd64", optimized) == "znver4", "preserve Zen 4");
    require(kernelVariant("amd64", "6.17.0-liquorix-amd64") == "generic", "legacy generic kernel");
    require(kernelVariant("arm64", optimized) == "generic", "ARM64 has no Zen 4 variant");
    require(!validTarget("arm64", "znver4"), "reject ARM64/Zen 4 target");
}
void metadata()
{
    using namespace NutsSelection;
    Package parsed;
    require(readPackage("misleading-name.deb", "Package: " + optimizedModule +
        "\nArchitecture: amd64\nDepends: linux-image-" + optimized + ",\n linux-headers-" + optimized + "\n", parsed), "parse folded metadata");
    require(parsed.name == optimizedModule && parsed.depends.find("linux-headers-") != std::string::npos,
            "use control fields rather than filename");
    require(!readPackage("broken.deb", "Package: bad\n", parsed), "require package architecture");
    Metadata raw{{"MINTARGET", "7.1.0"}, {"OTAFILE", "amd64.squashfs"}, {"DPKG_AI_SUM", "amd64-hash"},
                 {"MIRROR1", "https://mirror.example/"}};
    Metadata selected;
    std::string error;
    require(metadataForArchitecture(raw, "amd64", selected, error), "legacy metadata remains amd64-compatible");
    require(selected["OTAFILE"] == "amd64.squashfs", "keep amd64 payload");
    require(!metadataForArchitecture(raw, "arm64", selected, error), "no ARM64 fallback to amd64 metadata");
    for (const auto* key : {"OTAFILE", "OTABRANCH", "OTASUM", "OTASIZE", "DPKG_AI_URL", "DPKG_AI_SUM",
                            "VAR_LIB_URL", "VAR_LIB_SUM", "NUTS_CCU_URL", "NUTS_CCU_CHECKSUM"}) raw[std::string("arm64/") + key] = "arm64-value";
    require(metadataForArchitecture(raw, "arm64", selected, error), "explicit ARM64 metadata accepted");
    require(selected["OTAFILE"] == "arm64-value" && selected["DPKG_AI_SUM"] == "arm64-value", "select ARM64 artifacts and hashes");
    require(selected["MINTARGET"] == "7.1.0" && selected["MIRROR1"] == "https://mirror.example/", "retain common release and mirrors");
    raw.erase("arm64/DPKG_AI_URL");
    require(!metadataForArchitecture(raw, "arm64", selected, error), "ARM64 requires an explicit package-tool binary");
    raw["amd64/OTAFILE"] = "scoped-amd64.squashfs";
    require(metadataForArchitecture(raw, "amd64", selected, error) && selected["OTAFILE"] == "scoped-amd64.squashfs", "amd64 sections override legacy fields");
}
void kernelsAndDrivers()
{
    using namespace NutsSelection;
    auto selected = selectPackages(payload(), "amd64", "generic", generic, true);
    require(selected.error.empty(), selected.error);
    require(includes(selected, "linux-image-" + generic), "generic image selected");
    require(includes(selected, genericModule), "generic NVIDIA modules selected");
    require(includes(selected, "nvidia-open-kernel-module-620"), "matching provider selected");
    require(!includes(selected, "linux-image-" + optimized) && !includes(selected, optimizedModule), "exclude Zen 4 from generic update");
    require(!includes(selected, "libcuda1-620", "i386"), "reject i386 packages on amd64");
    require(includes(selected, "shared-data", "all"), "preserve shared packages");
    require(!includes(selected, "arm-tool", "arm64") && !includes(selected, "linux-nitrux-arm64", "all"), "exclude ARM64 payload on amd64");

    selected = selectPackages(payload(), "amd64", "znver4", optimized, true);
    require(selected.error.empty(), selected.error);
    require(includes(selected, "linux-image-" + optimized) && includes(selected, optimizedModule), "select Zen 4 kernel and modules");
    require(!includes(selected, "linux-image-" + generic) && !includes(selected, genericModule), "exclude generic kernel and modules");
    require(!includes(selected, "nvidia-open-kernel-module-620"), "exclude provider tied to generic module");
    require(includes(selected, "libnvidia-glcore-620"), "userspace remains shared");

    selected = selectPackages(payload(), "amd64", "znver4", optimized, false);
    require(selected.error.empty() && !includes(selected, optimizedModule), "non-NVIDIA machine excludes module sets");
    selected = selectPackages(payload(), "arm64", "generic", generic, false);
    require(selected.error.empty(), selected.error);
    require(includes(selected, "linux-image-" + generic, "arm64") && includes(selected, "arm-tool", "arm64"), "select ARM64 packages");
    require(!includes(selected, "linux-image-" + generic) && !includes(selected, "libcuda1-620", "i386"), "exclude x86 packages on ARM64");
    require(includes(selected, "linux-nitrux-arm64", "all"), "select ARM64 metapackage");
}
void arm64Nvidia()
{
    using namespace NutsSelection;
    auto packages = payload();
    packages.push_back(package(genericModule, "arm64", "linux-image-" + generic + ", linux-headers-" + generic));
    packages.push_back(package("nvidia-open-kernel-module-620", "arm64", genericModule));
    packages.push_back(package("libnvidia-glcore-620", "arm64"));
    auto selected = selectPackages(packages, "arm64", "generic", generic, true);
    require(selected.error.empty(), selected.error);
    require(includes(selected, genericModule, "arm64"), "ARM64 NVIDIA modules selected");
    require(includes(selected, "nvidia-open-kernel-module-620", "arm64"), "ARM64 NVIDIA provider selected");
    require(includes(selected, "libnvidia-glcore-620", "arm64"), "ARM64 NVIDIA userspace selected");
    require(!includes(selected, genericModule) && !includes(selected, optimizedModule), "ARM64 excludes both amd64 NVIDIA module sets");
    selected = selectPackages(packages, "arm64", "generic", generic, false);
    require(selected.error.empty() && !includes(selected, genericModule, "arm64"), "ARM64 without NVIDIA excludes its module set");
    selected = selectPackages(payload(), "arm64", "generic", generic, true);
    require(!selected.error.empty(), "amd64 modules cannot satisfy ARM64 NVIDIA coverage");
    selected = selectPackages({package(genericModule, "arm64", "linux-image-" + generic)}, "arm64", "generic", generic, true);
    require(selected.error.empty() && includes(selected, genericModule, "arm64"), "ARM64 driver-only update matches running kernel");
}
void incompletePayloads()
{
    using namespace NutsSelection;
    auto selected = selectPackages({package("linux-image-" + generic), package("shared", "all")}, "amd64", "znver4", optimized, false);
    require(!selected.error.empty(), "missing selected kernel variant must fail before unpacking");
    selected = selectPackages({package("linux-image-" + optimized), package(genericModule, "amd64", "linux-image-" + generic)},
                               "amd64", "znver4", optimized, true);
    require(!selected.error.empty(), "missing matching NVIDIA set must fail");
    selected = selectPackages({package("linux-image-" + generic)}, "amd64", "generic", generic, true);
    require(!selected.error.empty(), "kernel update cannot drop NVIDIA modules");
    selected = selectPackages({package(genericModule, "amd64", "linux-image-" + generic),
                              package(optimizedModule, "amd64", "linux-image-" + optimized)}, "amd64", "znver4", optimized, true);
    require(selected.error.empty() && includes(selected, optimizedModule) && !includes(selected, genericModule), "driver-only update follows running kernel");
    selected = selectPackages({package(genericModule, "amd64", "linux-image-" + generic)}, "amd64", "generic", "7.3.6-nitrux", true);
    require(!selected.error.empty(), "driver-only update rejects unrelated kernel release");
    selected = selectPackages({package("foreign", "amd64")}, "arm64", "generic", generic, false);
    require(!selected.error.empty(), "reject entirely incompatible archive");
    selected = selectPackages(payload(), "arm64", "znver4", optimized, false);
    require(!selected.error.empty(), "reject unsupported target combination");
}
void binaries()
{
    using namespace NutsSelection;
    std::string header(20, '\0');
    header.replace(0, 4, "\x7f" "ELF");
    header[4] = 2;
    header[5] = 1;
    header[18] = 62;
    require(executableMatches(header, "amd64", false), "amd64 executable");
    require(!executableMatches(header, "arm64", false), "reject amd64 executable on ARM64");
    header[18] = static_cast<char>(183);
    require(executableMatches(header, "arm64", false), "ARM64 executable");
    require(!executableMatches(header, "amd64", false), "reject ARM64 executable on amd64");
    require(executableMatches("#!/bin/sh\n", "arm64", true), "allow declared architecture-neutral script");
    require(!executableMatches("#!/bin/sh\n", "arm64", false), "package AppImage must be native ELF");
    require(!executableMatches("garbage", "arm64", true), "reject unrecognized executable");
    header[4] = 1;
    require(!executableMatches(header, "arm64", false), "reject 32-bit tool");
}
} // namespace

int main()
{
    targets(); metadata(); kernelsAndDrivers(); arm64Nvidia(); incompletePayloads(); binaries();
    std::cout << "NUTS update selection: " << checks << " checks passed\n";
    return EXIT_SUCCESS;
}
