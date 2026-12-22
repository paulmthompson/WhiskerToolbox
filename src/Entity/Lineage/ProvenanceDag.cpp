/**
 * @file ProvenanceDag.cpp
 * @brief Deterministic 64-bit Merkle hash composition for ProvenanceDag nodes and root anchors
 */
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <bit>
#include <cassert>
#include <cstring>

namespace Neuralyzer::Entity::Lineage {

namespace {

class MerkleHasher64 {
public:
    explicit constexpr MerkleHasher64(std::uint64_t seed) noexcept
        : m_state(avalanche(seed ^ 0x9E3779B185EBCA87ULL)) {}

    constexpr void mixU64(std::uint64_t v) noexcept {
        std::uint64_t k = v * 0xC2B2AE3D27D4EB4FULL;
        k = std::rotl(k, 31);
        k *= 0x9E3779B185EBCA87ULL;
        m_state ^= k;
        m_state = std::rotl(m_state, 27) * 0x9E3779B185EBCA87ULL + 0x85EBCA77C2B2AE63ULL;
    }

    constexpr void mixI64(std::int64_t v) noexcept {
        mixU64(static_cast<std::uint64_t>(v));
    }

    void mixDouble(double v) noexcept {
        // Normalize -0.0 to +0.0 for deterministic hashing
        double const clean = (v == 0.0) ? 0.0 : v;
        std::uint64_t bits = 0ULL;
        std::memcpy(&bits, &clean, sizeof(bits));
        mixU64(bits);
    }

    void mixString(std::string_view sv) noexcept {
        mixU64(static_cast<std::uint64_t>(sv.size()));
        auto const * bytes = sv.data();
        std::size_t const len = sv.size();
        std::size_t offset = 0U;
        while (offset + 8U <= len) {
            std::uint64_t word = 0ULL;
            for (std::size_t b = 0U; b < 8U; ++b) {
                word |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[offset + b]))
                        << (b * 8U);
            }
            mixU64(word);
            offset += 8U;
        }
        if (offset < len) {
            std::uint64_t tail = 0ULL;
            for (std::size_t b = 0U; offset + b < len; ++b) {
                tail |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[offset + b]))
                        << (b * 8U);
            }
            mixU64(tail);
        }
    }

    constexpr void mixVersionedId(VersionedEntityId vid) noexcept {
        mixU64(vid.id.id);
        mixU64(static_cast<std::uint64_t>(vid.version));
    }

    [[nodiscard]] constexpr std::uint64_t finish() const noexcept {
        std::uint64_t const h = avalanche(m_state);
        return (h == 0ULL) ? 1ULL : h;
    }

private:
    [[nodiscard]] static constexpr std::uint64_t avalanche(std::uint64_t x) noexcept {
        x ^= x >> 33U;
        x *= 0xC2B2AE3D27D4EB4FULL;
        x ^= x >> 29U;
        x *= 0x165667B19E3779F9ULL;
        x ^= x >> 32U;
        return x;
    }

    std::uint64_t m_state{0ULL};
};

void mixMappingDescriptor(MerkleHasher64 & hasher, MappingDescriptor const & mapping) noexcept {
    hasher.mixU64(static_cast<std::uint64_t>(mapping.index()));
    if (auto const * aff = std::get_if<AffineBijection1To1>(&mapping)) {
        hasher.mixU64(static_cast<std::uint64_t>(aff->element_count));
        hasher.mixI64(static_cast<std::int64_t>(aff->src_offset));
    } else if (auto const * bm = std::get_if<BitmaskSurvivor1To1>(&mapping)) {
        hasher.mixU64(static_cast<std::uint64_t>(bm->sourceCount()));
        hasher.mixU64(static_cast<std::uint64_t>(bm->survivorCount()));
        auto const words = bm->words();
        hasher.mixU64(static_cast<std::uint64_t>(words.size()));
        for (std::uint64_t const w: words) {
            hasher.mixU64(w);
        }
    } else if (auto const * pr = std::get_if<PiecewiseRunMap>(&mapping)) {
        auto const runs = pr->runs();
        hasher.mixU64(static_cast<std::uint64_t>(runs.size()));
        for (ContiguousIndexRun const & r: runs) {
            hasher.mixU64(static_cast<std::uint64_t>(r.dst_start));
            hasher.mixU64(static_cast<std::uint64_t>(r.src_start));
            hasher.mixU64(static_cast<std::uint64_t>(r.count));
        }
        auto const outliers = pr->outliers();
        hasher.mixU64(static_cast<std::uint64_t>(outliers.size()));
        for (SparseIndexOutlier const & o: outliers) {
            hasher.mixU64(static_cast<std::uint64_t>(o.dst_idx));
            hasher.mixU64(static_cast<std::uint64_t>(o.src_idx));
        }
    } else if (auto const * tg = std::get_if<TimeGroupedMapping>(&mapping)) {
        hasher.mixU64(static_cast<std::uint64_t>(tg->kind));
        hasher.mixU64(static_cast<std::uint64_t>(tg->retained_src_frame_rle.size()));
        for (RleFrameBoundary const & b: tg->retained_src_frame_rle) {
            hasher.mixI64(b.start_frame.getValue());
            hasher.mixU64(static_cast<std::uint64_t>(b.frame_run_length));
            hasher.mixU64(static_cast<std::uint64_t>(b.elements_per_frame));
        }
    }
}

void mixCouplingStencil(MerkleHasher64 & hasher, CouplingStencil const & stencil) noexcept {
    hasher.mixU64(static_cast<std::uint64_t>(stencil.index()));
    if (std::holds_alternative<PointwiseCoupling>(stencil)) {
        hasher.mixU64(0x50545753ULL);
    } else if (auto const * ws = std::get_if<WindowStencil>(&stencil)) {
        hasher.mixI64(ws->past_extent);
        hasher.mixI64(ws->future_extent);
        hasher.mixU64(ws->in_clock_ticks ? 1ULL : 0ULL);
        hasher.mixDouble(ws->noise_variance_gain);
        hasher.mixDouble(ws->second_moment_h2);
    } else if (auto const * iv = std::get_if<IntervalWindowCoupling>(&stencil)) {
        hasher.mixI64(iv->pre_offset_ticks.getValue());
        hasher.mixI64(iv->post_offset_ticks.getValue());
    } else if (auto const * gm = std::get_if<GlobalMomentCoupling>(&stencil)) {
        hasher.mixU64(gm->couples_all_times ? 1ULL : 0ULL);
        hasher.mixU64(static_cast<std::uint64_t>(gm->estimated_dofs));
    }
}

}// namespace

std::uint64_t computeBaselineRevisionMerkleHash(VersionedEntityId entity) noexcept {
    MerkleHasher64 hasher(0x4D414E55414C5F56ULL);
    hasher.mixVersionedId(entity);
    return hasher.finish();
}

std::uint64_t computeFileOriginMerkleHash(
        VersionedEntityId entity,
        FileOriginRecord const & origin) noexcept {
    MerkleHasher64 hasher(0x46494C455F4F5247ULL);
    hasher.mixVersionedId(entity);
    hasher.mixString(origin.filepath);
    hasher.mixString(origin.format);
    hasher.mixString(origin.data_type);
    hasher.mixString(origin.load_params_json);
    return hasher.finish();
}

std::uint64_t computeGeneratorRecipeMerkleHash(
        VersionedEntityId entity,
        GeneratorRecipeRecord const & recipe) noexcept {
    MerkleHasher64 hasher(0x47454E5F52454350ULL);
    hasher.mixVersionedId(entity);
    hasher.mixString(recipe.generator_name);
    hasher.mixString(recipe.output_type);
    hasher.mixString(recipe.params_json);
    return hasher.finish();
}

std::uint64_t computeOpNodeMerkleHash(
        OpNode const & node,
        std::span<std::uint64_t const> input_merkle_hashes) noexcept {
    assert(input_merkle_hashes.size() == node.inputs.size());
    MerkleHasher64 hasher(0x4F505F4E4F44455FULL);

    hasher.mixU64(static_cast<std::uint64_t>(node.inputs.size()));
    for (std::size_t i = 0U; i < node.inputs.size(); ++i) {
        OpInputEdge const & in_edge = node.inputs[i];
        hasher.mixVersionedId(in_edge.source);
        hasher.mixU64(static_cast<std::uint64_t>(in_edge.kind));
        hasher.mixU64(static_cast<std::uint64_t>(in_edge.input_slot_idx));
        hasher.mixU64(input_merkle_hashes[i]);
    }

    hasher.mixU64(static_cast<std::uint64_t>(node.steps.size()));
    for (StepRecipe const & step: node.steps) {
        hasher.mixString(step.operation_name);
        hasher.mixString(step.params_json);
    }

    hasher.mixU64(static_cast<std::uint64_t>(node.outputs.size()));
    for (OpOutputEdge const & out_edge: node.outputs) {
        hasher.mixU64(static_cast<std::uint64_t>(out_edge.mapping_input_slot));
        mixMappingDescriptor(hasher, out_edge.mapping);
        mixCouplingStencil(hasher, out_edge.stencil);
    }

    return hasher.finish();
}

}// namespace Neuralyzer::Entity::Lineage
