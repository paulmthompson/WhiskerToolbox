/**
 * @file UncertaintyStore.cpp
 * @brief Implementation of the external version-keyed UncertaintyStore sidecar.
 */

#include "Diagnostics/Uncertainty/UncertaintyStore.hpp"

#include <algorithm>
#include <utility>

namespace Neuralyzer::Diagnostics {

bool UncertaintyStore::put(
        VersionedEntityId target,
        std::string source_label,
        PropagatedUncertainty uncertainty) {
    if (!target.isValid() || source_label.empty() || !isValid(uncertainty)) {
        return false;
    }

    UncertaintyKey key{
            .target = target,
            .source_label = std::move(source_label),
    };
    _entries.insert_or_assign(std::move(key), std::move(uncertainty));
    return true;
}

std::optional<PropagatedUncertainty> UncertaintyStore::get(
        VersionedEntityId target,
        std::string_view source_label) const {
    if (!target.isValid() || source_label.empty()) {
        return std::nullopt;
    }

    UncertaintyKey const lookup{
            .target = target,
            .source_label = std::string(source_label),
    };
    auto const it = _entries.find(lookup);
    if (it == _entries.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<std::pair<std::string, PropagatedUncertainty>> UncertaintyStore::listFor(
        VersionedEntityId target) const {
    std::vector<std::pair<std::string, PropagatedUncertainty>> out;
    if (!target.isValid()) {
        return out;
    }

    for (auto const & [key, value]: _entries) {
        if (key.target == target) {
            out.emplace_back(key.source_label, value);
        }
    }

    std::ranges::sort(out, [](auto const & lhs, auto const & rhs) {
        return lhs.first < rhs.first;
    });
    return out;
}

std::size_t UncertaintyStore::pruneStale(
        EntityId container_id,
        std::uint32_t current_version) {
    return std::erase_if(_entries, [container_id, current_version](auto const & entry) {
        return entry.first.target.id == container_id &&
               entry.first.target.version != current_version;
    });
}

std::size_t UncertaintyStore::eraseContainer(EntityId container_id) {
    return std::erase_if(_entries, [container_id](auto const & entry) {
        return entry.first.target.id == container_id;
    });
}

void UncertaintyStore::clear() noexcept {
    _entries.clear();
}

std::size_t UncertaintyStore::size() const noexcept {
    return _entries.size();
}

bool UncertaintyStore::empty() const noexcept {
    return _entries.empty();
}

}// namespace Neuralyzer::Diagnostics
