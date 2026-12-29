#pragma once

#include "sim/sca_parser.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::sim {

/// The .sca files by path, each parsed when it is first asked for. Null for one that cannot be
/// read.
class AnimCache {
public:
    explicit AnimCache(vfs::VirtualFileSystem* vfs);

    const SCAData* get(const std::string& vfs_path);

    /// For tests.
    void inject(const std::string& path, SCAData data) {
        cache_[path] = std::make_unique<SCAData>(std::move(data));
    }

private:
    vfs::VirtualFileSystem* vfs_;
    std::unordered_map<std::string, std::unique_ptr<SCAData>> cache_;
    std::unordered_set<std::string> failed_;
};

} // namespace osc::sim
