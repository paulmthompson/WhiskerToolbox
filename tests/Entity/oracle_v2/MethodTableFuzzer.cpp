/**
 * @file MethodTableFuzzer.cpp
 * @brief Implementation of MethodFuzzSession, listAllDataObjectMethods(), smoke sweep, and parallel fuzzer
 */
#include "oracle_v2/MethodTableFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "oracle_v2/CowViewIsolationVerifier.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

MethodFuzzSession::MethodFuzzSession()
    : dm(std::make_unique<DataManager>()) {}

MethodFuzzSession::~MethodFuzzSession() = default;
MethodFuzzSession::MethodFuzzSession(MethodFuzzSession &&) noexcept = default;
MethodFuzzSession & MethodFuzzSession::operator=(MethodFuzzSession &&) noexcept = default;

namespace {

constexpr std::array<DM_DataType, 5> kDiscreteFamilies = {
        DM_DataType::Points,
        DM_DataType::Line,
        DM_DataType::Mask,
        DM_DataType::DigitalEvent,
        DM_DataType::DigitalInterval};

template<typename Fn>
void forEachFuzzedContainerType(Fn && fn) {
    fn.template operator()<PointData>();
    fn.template operator()<LineData>();
    fn.template operator()<MaskData>();
    fn.template operator()<DigitalEventSeries>();
    fn.template operator()<DigitalIntervalSeries>();
    fn.template operator()<AnalogTimeSeries>();
    fn.template operator()<TensorData>();
}

void seedSessionClocks(MethodFuzzSession & session) {
    auto clocks = TestStochastic::seedTwoClockWorkspace(*session.dm);
    session.primary_clock = std::move(clocks.primary_clock);
    session.secondary_clock = std::move(clocks.secondary_clock);
}

void finalizeSessionSnapshotAndGroups(
        MethodFuzzSession & session,
        bool const capture_final_snapshot = true) {
    DataManager & dm = *session.dm;

    if (EntityGroupManager * gm = dm.getEntityGroupManager()) {
        session.group_alpha = gm->createGroup("g_alpha", "Alpha");
        session.group_beta = gm->createGroup("g_beta", "Beta");

        std::vector<EntityId> all_live;
        for (EntityId const cid: dm.getAllContainerIds()) {
            auto owned = TestStochastic::collectOwnedDiscreteElements(dm, cid);
            all_live.insert(all_live.end(), owned.begin(), owned.end());
        }
        std::ranges::sort(all_live);
        auto const [dup_begin, dup_end] = std::ranges::unique(all_live);
        all_live.erase(dup_begin, dup_end);

        for (std::size_t i = 0; i < all_live.size(); ++i) {
            if ((i % 3U) == 0U) {
                gm->addEntityToGroup(session.group_alpha, all_live[i]);
            } else if ((i % 4U) == 0U) {
                gm->addEntityToGroup(session.group_beta, all_live[i]);
            }
        }
    }

    if (capture_final_snapshot) {
        captureIdentitySnapshotInto(dm, session.current_snapshot);
        (void) session.ledger.recordSnapshot(session.current_snapshot);
    }
}

template<typename ContainerT>
MethodInvocationOutcome dispatchTypedTableEntry(
        MethodFuzzSession & session,
        std::string const & key,
        std::size_t entry_idx,
        std::mt19937_64 & rng) {
    auto const table = DataObjectMethodTable<ContainerT>::entries();
    DataObjectMethodEntry<ContainerT> const & entry = table[entry_idx];
    auto ptr = session.dm->getData<ContainerT>(key);
    if (!ptr) {
        throw std::logic_error("MethodFuzzSession missing hosted container '" + key + "'");
    }
    return entry.invoke(session, key, *ptr, rng);
}

template<typename ContainerT>
MethodInvocationOutcome dispatchRandomTableEntry(
        MethodFuzzSession & session,
        std::string const & key,
        std::span<std::size_t const> allowed_indices,
        std::mt19937_64 & rng) {
    auto const table = DataObjectMethodTable<ContainerT>::entries();
    std::size_t const idx =
            allowed_indices.empty()
                    ? TestStochastic::randomIndex(rng, table.size())
                    : allowed_indices[TestStochastic::randomIndex(rng, allowed_indices.size())];
    if constexpr (std::is_same_v<ContainerT, DigitalEventSeries>) {
        if (allowed_indices.empty() && table[idx].method_name == "clear" &&
            (rng() & 3ULL) != 0ULL) {
            // Dampen full-series clear so multi-step event traces stay populated
            return dispatchTypedTableEntry<ContainerT>(session, key, 3U, rng);
        }
    }
    return dispatchTypedTableEntry<ContainerT>(session, key, idx, rng);
}

[[nodiscard]] std::size_t familySlotIndex(DM_DataType data_type) noexcept {
    auto const & all_families = TestStochastic::kSeededWorkspaceFamilies;
    for (std::size_t i = 0U; i < all_families.size(); ++i) {
        if (all_families[i] == data_type) {
            return i;
        }
    }
    return all_families.size();
}

MethodInvocationOutcome executeRandomStepOnTargets(
        MethodFuzzSession & session,
        std::span<TestStochastic::HostedDataSlot const> active_targets,
        std::array<std::vector<std::size_t>, 7> const & per_family_active,
        std::mt19937_64 & rng,
        std::string_view & out_selected_key) {
    TestStochastic::HostedDataSlot const slot =
            active_targets[TestStochastic::randomIndex(rng, active_targets.size())];
    out_selected_key = slot.key;
    std::string const key{slot.key};
    std::size_t const fam_idx = familySlotIndex(slot.data_type);
    std::span<std::size_t const> const allowed =
            (fam_idx < per_family_active.size())
                    ? std::span<std::size_t const>{per_family_active[fam_idx]}
                    : std::span<std::size_t const>{};

    switch (slot.data_type) {
        case DM_DataType::Points:
            return dispatchRandomTableEntry<PointData>(session, key, allowed, rng);
        case DM_DataType::Line:
            return dispatchRandomTableEntry<LineData>(session, key, allowed, rng);
        case DM_DataType::Mask:
            return dispatchRandomTableEntry<MaskData>(session, key, allowed, rng);
        case DM_DataType::DigitalEvent:
            return dispatchRandomTableEntry<DigitalEventSeries>(session, key, allowed, rng);
        case DM_DataType::DigitalInterval:
            return dispatchRandomTableEntry<DigitalIntervalSeries>(session, key, allowed, rng);
        case DM_DataType::Analog:
            return dispatchRandomTableEntry<AnalogTimeSeries>(session, key, allowed, rng);
        case DM_DataType::Tensor:
            return dispatchRandomTableEntry<TensorData>(session, key, allowed, rng);
        case DM_DataType::Media:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }
    throw std::logic_error("Unhandled DM_DataType in executeRandomStepOnTargets");
}

struct TraceRecord {
    std::string_view type_name{};
    std::string_view method_name{};
    std::string primary_key{};
    std::string secondary_key{};
    std::string_view fallback_key{};
};

[[nodiscard]] std::string formatTraceRecord(TraceRecord const & rec) {
    std::string out;
    out.reserve(64U);
    out.append(rec.type_name);
    out.append("::");
    out.append(rec.method_name);
    out.push_back('(');
    if (!rec.primary_key.empty()) {
        out.append(rec.primary_key);
        if (!rec.secondary_key.empty()) {
            out.append("->");
            out.append(rec.secondary_key);
        }
    } else {
        out.append(rec.fallback_key);
    }
    out.push_back(')');
    return out;
}

}// namespace

std::vector<ErasedMethodDescriptor> listAllDataObjectMethods() {
    std::vector<ErasedMethodDescriptor> out;
    out.reserve(80U);
    forEachFuzzedContainerType([&out]<typename ContainerT>() {
        constexpr DM_DataType kDataType =
                Neuralyzer::TypeTraits::containerToDmDataType<ContainerT>();
        for (auto const & entry: DataObjectMethodTable<ContainerT>::entries()) {
            out.push_back(ErasedMethodDescriptor{
                    .data_type = kDataType,
                    .type_name = entry.type_name,
                    .method_name = entry.method_name,
                    .declared_contract = entry.declared_contract});
        }
    });
    return out;
}

MethodFuzzSession createSeededMethodFuzzSession(std::uint64_t seed) {
    commands::CommandGuard const command_guard;
    std::mt19937_64 rng(seed ^ 0x9E37'79B9'7F4A'7C15ULL);

    MethodFuzzSession session;
    std::vector<TestStochastic::HostedDataSlot> unused_targets;
    unused_targets.reserve(18U);
    auto clocks = TestStochastic::seedAllWorkspaceFamilies(
            *session.dm, rng, session.next_payload_serial, unused_targets);
    session.primary_clock = std::move(clocks.primary_clock);
    session.secondary_clock = std::move(clocks.secondary_clock);
    finalizeSessionSnapshotAndGroups(session);
    return session;
}

std::string MethodFuzzRunReport::formatFailure() const {
    if (ok) {
        return "MethodFuzzRunReport: OK";
    }
    if (!unique_failures.empty()) {
        return TestStochastic::formatDeduplicatedFailures(
                unique_failures, listAllDataObjectMethods().size(), "methods");
    }
    std::ostringstream oss;
    oss << "ShadowOracle v2 Method-Table Fuzzer FAILED at seed=" << failing_seed
        << ", step=" << failing_step << ":\n";
    if (!failing_seed_swarm_methods.empty()) {
        oss << "Active swarm (" << failing_seed_swarm_methods.size() << " methods): [";
        for (std::size_t i = 0; i < failing_seed_swarm_methods.size(); ++i) {
            if (i > 0U) {
                oss << ", ";
            }
            oss << failing_seed_swarm_methods[i];
        }
        oss << "]\n";
    }
    oss << failure_report << "\nExecuted trace for seed " << failing_seed << " ("
        << failing_seed_trace.size() << " step(s)):\n";
    for (std::size_t i = 0; i < failing_seed_trace.size(); ++i) {
        oss << "  [" << i << "] " << failing_seed_trace[i] << "\n";
    }
    return oss.str();
}

MethodFuzzRunReport runExhaustiveMethodTableSmokeSweep(std::uint64_t seed) {
    auto const t_start = std::chrono::steady_clock::now();
    MethodFuzzRunReport report;
    MethodFuzzSession session = createSeededMethodFuzzSession(seed);
    std::mt19937_64 rng(seed);
    std::vector<std::string> trace;

    MultiClockTimeEntityTracker time_tracker;
    time_tracker.seedSessionTimeEntities(session, rng);

    FrozenCowViewPool cow_pool(16U);
    std::array<TestStochastic::HostedDataSlot, 9> const smoke_cow_slots = {{
            {.key = "ev_a", .data_type = DM_DataType::DigitalEvent},
            {.key = "iv_dis_a", .data_type = DM_DataType::DigitalInterval},
            {.key = "iv_ovl_a", .data_type = DM_DataType::DigitalInterval},
            {.key = "ana_dense", .data_type = DM_DataType::Analog},
            {.key = "ana_sparse", .data_type = DM_DataType::Analog},
            {.key = "ten_ord", .data_type = DM_DataType::Tensor},
            {.key = "ten_iv", .data_type = DM_DataType::Tensor},
            {.key = "ten_time", .data_type = DM_DataType::Tensor},
            {.key = "ten_eid", .data_type = DM_DataType::Tensor},
    }};
    for (TestStochastic::HostedDataSlot const & slot: smoke_cow_slots) {
        std::array<TestStochastic::HostedDataSlot, 1> const single{slot};
        if (cow_pool.pinRandomViewFromSession(session, single, 0U, rng)) {
            ++report.cow_views_pinned;
        }
    }

    auto run_all_for = [&]<typename ContainerT>(std::string const & key) -> bool {
        auto const table = DataObjectMethodTable<ContainerT>::entries();
        for (std::size_t idx = 0; idx < table.size(); ++idx) {
            std::size_t const step_index = report.total_operations_executed;
            MethodInvocationOutcome outcome =
                    dispatchTypedTableEntry<ContainerT>(session, key, idx, rng);
            std::string const step_desc = formatTraceRecord(TraceRecord{
                    .type_name = outcome.type_name,
                    .method_name = outcome.method_name,
                    .primary_key = outcome.scope.primary_key,
                    .secondary_key = outcome.scope.secondary_key,
                    .fallback_key = key});
            outcome.scope.operation_label = step_desc;
            trace.push_back(step_desc);

            IdentitySnapshot next_snapshot = captureIdentitySnapshot(*session.dm);
            ContractVerificationReport step_ver = verifyLiveContractTransition(
                    *session.dm,
                    outcome.effective_contract,
                    outcome.scope,
                    session.current_snapshot,
                    next_snapshot,
                    session.ledger);

            ++report.cow_view_verifications_run;
            if (auto cow_err = cow_pool.verifyAllPinnedViews(step_index)) {
                step_ver.violations.push_back(std::move(*cow_err));
            }

            std::string const qualified =
                    std::string(outcome.type_name) + "::" + std::string(outcome.method_name);
            ++report.total_operations_executed;
            ++report.live_invariant_audits_run;
            ++report.executions_by_contract[outcome.effective_contract];
            ++report.executions_by_qualified_method[qualified];

            if (!step_ver.ok()) {
                report.ok = false;
                report.failing_seed = seed;
                report.failing_step = step_index;
                report.failure_report = step_ver.formatReport();
                report.failing_seed_trace = std::move(trace);
                return false;
            }
            session.current_snapshot = std::move(next_snapshot);

            ++report.multi_clock_audits_run;
            if (auto clk_err = time_tracker.verifyInvariants(session)) {
                report.ok = false;
                report.failing_seed = seed;
                report.failing_step = step_index;
                report.failure_report = std::move(*clk_err);
                report.failing_seed_trace = std::move(trace);
                return false;
            }
        }
        return true;
    };

    if (run_all_for.template operator()<PointData>("pts_a") &&
        run_all_for.template operator()<LineData>("line_a") &&
        run_all_for.template operator()<MaskData>("mask_a") &&
        run_all_for.template operator()<DigitalEventSeries>("ev_a") &&
        run_all_for.template operator()<DigitalIntervalSeries>("iv_dis_a") &&
        run_all_for.template operator()<DigitalIntervalSeries>("iv_ovl_a") &&
        run_all_for.template operator()<AnalogTimeSeries>("ana_dense") &&
        run_all_for.template operator()<AnalogTimeSeries>("ana_sparse") &&
        run_all_for.template operator()<TensorData>("ten_ord") &&
        run_all_for.template operator()<TensorData>("ten_iv") &&
        run_all_for.template operator()<TensorData>("ten_time") &&
        run_all_for.template operator()<TensorData>("ten_eid") &&
        run_all_for.template operator()<TensorData>("ten_lazy")) {
        report.seeds_completed = 1U;
    }

    auto const t_end = std::chrono::steady_clock::now();
    report.elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
    return report;
}

MethodFuzzRunReport runMethodTableFuzzSuite(MethodFuzzConfig const & config) {
    auto const t_start = std::chrono::steady_clock::now();

    struct MethodCounterKey {
        std::string_view type_name;
        std::string_view method_name;
    };

    struct FlatCatalogEntry {
        std::size_t family_idx{0};
        std::size_t local_idx{0};
        std::string_view type_name{};
        std::string_view method_name{};
    };
    std::vector<FlatCatalogEntry> flat_catalog;
    std::vector<std::uint8_t> destructive_mask;
    flat_catalog.reserve(80U);
    destructive_mask.reserve(80U);
    std::size_t cur_family_idx = 0U;
    forEachFuzzedContainerType([&]<typename ContainerT>() {
        auto const entries = DataObjectMethodTable<ContainerT>::entries();
        for (std::size_t local = 0U; local < entries.size(); ++local) {
            flat_catalog.push_back(FlatCatalogEntry{
                    .family_idx = cur_family_idx,
                    .local_idx = local,
                    .type_name = entries[local].type_name,
                    .method_name = entries[local].method_name});
            destructive_mask.push_back(
                    entries[local].declared_contract == IdentityContract::MonotonicTombstone
                            ? 1U
                            : 0U);
        }
        ++cur_family_idx;
    });

    struct WorkerSliceResult {
        bool ok{true};
        std::uint64_t failing_seed{0};
        std::size_t failing_step{0};
        std::string failure_report{};
        std::vector<std::string> failing_seed_trace{};
        std::vector<std::string> failing_seed_swarm_methods{};
        std::size_t seeds_completed{0};
        std::size_t swarm_seeds_executed{0};
        std::size_t total_operations_executed{0};
        std::size_t live_invariant_audits_run{0};
        std::size_t cow_views_pinned{0};
        std::size_t cow_view_verifications_run{0};
        std::size_t multi_clock_audits_run{0};
        std::array<std::size_t, 7> contract_counts{};
        std::vector<std::pair<MethodCounterKey, std::size_t>> method_histogram;
    };

    std::size_t num_workers = config.worker_threads;
    if (num_workers == 0U) {
        unsigned int const hw = std::thread::hardware_concurrency();
        num_workers = std::clamp<std::size_t>(hw > 0U ? hw : 2U, 1U, 8U);
    }
    if (config.num_seeds > 0U) {
        num_workers = std::min(num_workers, config.num_seeds);
    } else {
        num_workers = 1U;
    }

    std::atomic<bool> stop_requested{false};
    std::size_t const max_unique_failures = std::max<std::size_t>(1U, config.max_unique_failures);
    std::mutex failures_mutex;
    std::map<std::string, std::size_t> seen_failure_keys;
    std::vector<TestStochastic::DeduplicatedSeedFailure> shared_unique_failures;

    auto record_dedup_failure = [&](std::uint64_t const seed,
                                    std::size_t const step,
                                    std::string_view const verb,
                                    std::string_view const phase,
                                    std::string failure_msg,
                                    std::vector<std::string> swarm_verbs,
                                    std::vector<std::string> trace) {
        std::string const key =
                TestStochastic::normalizeFailureDedupKey(verb, phase, failure_msg);
        std::scoped_lock const lock(failures_mutex);
        auto const it = seen_failure_keys.find(key);
        if (it != seen_failure_keys.end()) {
            auto & rec = shared_unique_failures[it->second];
            ++rec.duplicate_hits;
            if (seed < rec.first_seed) {
                rec.first_seed = seed;
                rec.failing_step = step;
                rec.failure_report = std::move(failure_msg);
                rec.active_swarm_verbs = std::move(swarm_verbs);
                rec.failing_seed_trace = std::move(trace);
            }
            return;
        }
        if (shared_unique_failures.size() < max_unique_failures) {
            seen_failure_keys.emplace(key, shared_unique_failures.size());
            shared_unique_failures.push_back(TestStochastic::DeduplicatedSeedFailure{
                    .dedup_key = key,
                    .first_seed = seed,
                    .failing_step = step,
                    .duplicate_hits = 1U,
                    .failure_report = std::move(failure_msg),
                    .active_swarm_verbs = std::move(swarm_verbs),
                    .failing_seed_trace = std::move(trace)});
        }
        if (shared_unique_failures.size() >= max_unique_failures) {
            stop_requested.store(true, std::memory_order_relaxed);
        }
    };

    std::vector<WorkerSliceResult> worker_results(num_workers);
    std::atomic<std::size_t> next_seed_idx{0U};
    constexpr std::size_t kWorkStealBatchSize = 16U;

    auto run_worker_slice = [&](std::size_t const worker_idx) {
        commands::CommandGuard const command_guard;
        WorkerSliceResult & out = worker_results[worker_idx];
        out.method_histogram.reserve(80U);

        auto record_method_hit = [&](std::string_view t_name, std::string_view m_name) {
            for (auto & [k, cnt]: out.method_histogram) {
                if (k.type_name.data() == t_name.data() && k.method_name.data() == m_name.data()) {
                    ++cnt;
                    return;
                }
            }
            out.method_histogram.emplace_back(
                    MethodCounterKey{.type_name = t_name, .method_name = m_name}, 1U);
        };

        std::vector<TraceRecord> seed_trace;
        seed_trace.reserve(config.steps_per_seed);
        std::vector<TestStochastic::HostedDataSlot> active_targets;
        active_targets.reserve(8U);
        IdentitySnapshot next_snapshot;
        ContractVerificationReport step_ver;
        FrozenCowViewPool cow_pool(config.max_pinned_cow_views);
        MultiClockTimeEntityTracker time_tracker;
        std::array<std::vector<std::size_t>, 7> per_family_active{};
        for (auto & vec: per_family_active) {
            vec.reserve(16U);
        }

        while (!stop_requested.load(std::memory_order_relaxed)) {
            std::size_t const batch_begin =
                    next_seed_idx.fetch_add(kWorkStealBatchSize, std::memory_order_relaxed);
            if (batch_begin >= config.num_seeds) {
                break;
            }
            std::size_t const batch_end = std::min(config.num_seeds, batch_begin + kWorkStealBatchSize);
            for (std::size_t s = batch_begin; s < batch_end; ++s) {
                if (stop_requested.load(std::memory_order_relaxed)) {
                    return;
                }
                std::uint64_t const seed = config.start_seed + static_cast<std::uint64_t>(s);
                std::mt19937_64 init_rng(seed ^ 0x9E37'79B9'7F4A'7C15ULL);
                std::mt19937_64 aux_rng(seed ^ 0xD1B5'4A32'D192'ED03ULL);

                MethodFuzzSession session;
                seedSessionClocks(session);
                active_targets.clear();
                cow_pool.clear();
                time_tracker.reset();

                std::mt19937_64 step_rng(seed);
                std::vector<std::size_t> const global_active =
                        TestStochastic::selectSwarmVerbIndices(
                                flat_catalog.size(), destructive_mask, config.swarm_policy, step_rng);
                bool const is_swarm_seed = global_active.size() < flat_catalog.size();
                for (auto & vec: per_family_active) {
                    vec.clear();
                }
                if (is_swarm_seed) {
                    ++out.swarm_seeds_executed;
                    for (std::size_t const g_idx: global_active) {
                        auto const & item = flat_catalog[g_idx];
                        per_family_active[item.family_idx].push_back(item.local_idx);
                    }
                }

                auto const & all_families = TestStochastic::kSeededWorkspaceFamilies;
                DM_DataType fam_a = DM_DataType::Points;
                DM_DataType fam_b = DM_DataType::Line;
                if (is_swarm_seed) {
                    // Only seed families that actually drew >= 1 active method in the Swarm subset,
                    // so executeRandomStepOnTargets never falls back to the unrestricted method table.
                    std::vector<DM_DataType> active_discrete;
                    std::vector<DM_DataType> active_all;
                    active_discrete.reserve(kDiscreteFamilies.size());
                    active_all.reserve(all_families.size());
                    for (std::size_t fi = 0U; fi < all_families.size(); ++fi) {
                        if (!per_family_active[fi].empty()) {
                            active_all.push_back(all_families[fi]);
                            if (std::ranges::find(kDiscreteFamilies, all_families[fi]) !=
                                kDiscreteFamilies.end()) {
                                active_discrete.push_back(all_families[fi]);
                            }
                        }
                    }
                    if (!active_discrete.empty()) {
                        fam_a = active_discrete[static_cast<std::size_t>(seed % active_discrete.size())];
                    } else if (!active_all.empty()) {
                        fam_a = active_all[static_cast<std::size_t>(seed % active_all.size())];
                    }
                    std::vector<DM_DataType> second_pool;
                    second_pool.reserve(active_all.size());
                    for (DM_DataType const cand: active_all) {
                        if (cand != fam_a) {
                            second_pool.push_back(cand);
                        }
                    }
                    fam_b = !second_pool.empty()
                                    ? second_pool[TestStochastic::randomIndex(
                                              init_rng, second_pool.size())]
                                    : fam_a;
                } else {
                    fam_a = kDiscreteFamilies[static_cast<std::size_t>(
                            seed % kDiscreteFamilies.size())];
                    std::size_t fam_a_idx = 0U;
                    for (std::size_t fi = 0U; fi < all_families.size(); ++fi) {
                        if (all_families[fi] == fam_a) {
                            fam_a_idx = fi;
                            break;
                        }
                    }
                    std::size_t const offset =
                            1U + TestStochastic::randomIndex(init_rng, all_families.size() - 1U);
                    fam_b = all_families[(fam_a_idx + offset) % all_families.size()];
                }

                TestStochastic::seedWorkspaceFamily(
                        *session.dm,
                        fam_a,
                        session.primary_clock,
                        init_rng,
                        session.next_payload_serial,
                        active_targets);
                if (fam_b != fam_a) {
                    TestStochastic::seedWorkspaceFamily(
                            *session.dm,
                            fam_b,
                            session.primary_clock,
                            init_rng,
                            session.next_payload_serial,
                            active_targets);
                }
                finalizeSessionSnapshotAndGroups(session, !config.enable_multi_clock_time_entities);

                if (config.enable_multi_clock_time_entities) {
                    time_tracker.seedSessionTimeEntities(session, aux_rng);
                }
                auto build_swarm_methods_for_failure = [&]() {
                    std::vector<std::string> names;
                    if (is_swarm_seed) {
                        names.reserve(global_active.size());
                        for (std::size_t const g_idx: global_active) {
                            auto const & item = flat_catalog[g_idx];
                            names.push_back(
                                    std::string(item.type_name) + "::" +
                                    std::string(item.method_name));
                        }
                    }
                    return names;
                };
                seed_trace.clear();

                bool seed_failed = false;
                std::size_t current_step = 0U;
                std::string_view current_verb = "SeedInit";
                try {
                    for (std::size_t step = 0; step < config.steps_per_seed; ++step) {
                        current_step = step;
                        if (config.enable_cow_view_pool &&
                            config.cow_pin_stride > 0U &&
                            (step % config.cow_pin_stride) == 0U) {
                            current_verb = "FrozenCowViewPool::pin";
                            if (cow_pool.pinRandomViewFromSession(
                                        session, active_targets, step, aux_rng)) {
                                ++out.cow_views_pinned;
                            }
                        }

                        current_verb = "DataObjectMethod";
                        std::string_view selected_key;
                        MethodInvocationOutcome const outcome = executeRandomStepOnTargets(
                                session, active_targets, per_family_active, step_rng, selected_key);
                        current_verb = outcome.method_name;
                        seed_trace.push_back(TraceRecord{
                                .type_name = outcome.type_name,
                                .method_name = outcome.method_name,
                                .primary_key = outcome.scope.primary_key,
                                .secondary_key = outcome.scope.secondary_key,
                                .fallback_key = selected_key});

                        captureIdentitySnapshotInto(*session.dm, next_snapshot);
                        bool const run_live_audit =
                                (step + 1U == config.steps_per_seed) ||
                                (config.live_invariant_stride > 0U &&
                                 ((step + 1U) % config.live_invariant_stride) == 0U);

                        verifyContractTransitionInto(
                                outcome.effective_contract,
                                outcome.scope,
                                session.current_snapshot,
                                next_snapshot,
                                session.ledger,
                                step_ver);

                        bool const should_verify_cow =
                                config.enable_cow_view_pool &&
                                cow_pool.size() > 0U &&
                                (outcome.effective_contract != IdentityContract::IdentityInvariant ||
                                 (step + 1U == config.steps_per_seed));
                        if (should_verify_cow) {
                            ++out.cow_view_verifications_run;
                            if (auto cow_err = cow_pool.verifyAllPinnedViews(step)) {
                                step_ver.violations.push_back(std::move(*cow_err));
                            }
                        }

                        if (run_live_audit) {
                            EntityInvariantOptions live_opts{};
                            live_opts.expected_deleted_ids = next_snapshot.sorted_registry_tombstoned_ids;
                            EntityInvariantReport live_inv =
                                    validateEntityInvariants(*session.dm, live_opts);
                            for (std::string & v: live_inv.violations) {
                                step_ver.violations.push_back(
                                        "Live DataManager invariant violation: " + std::move(v));
                            }
                            ++out.live_invariant_audits_run;
                        }

                        ++out.total_operations_executed;
                        ++out.contract_counts[static_cast<std::size_t>(outcome.effective_contract)];
                        record_method_hit(outcome.type_name, outcome.method_name);

                        if (!step_ver.ok()) {
                            step_ver.operation_label = formatTraceRecord(seed_trace.back());
                            std::vector<std::string> formatted_trace;
                            formatted_trace.reserve(seed_trace.size());
                            for (TraceRecord const & tr: seed_trace) {
                                formatted_trace.push_back(formatTraceRecord(tr));
                            }
                            std::string const qualified_verb =
                                    std::string(outcome.type_name) + "::" +
                                    std::string(outcome.method_name);
                            record_dedup_failure(
                                    seed,
                                    step,
                                    qualified_verb,
                                    "exec",
                                    step_ver.formatReport(),
                                    build_swarm_methods_for_failure(),
                                    std::move(formatted_trace));
                            seed_failed = true;
                            break;
                        }

                        std::swap(session.current_snapshot, next_snapshot);

                        bool const run_clock_audit =
                                config.enable_multi_clock_time_entities &&
                                ((step + 1U == config.steps_per_seed) ||
                                 (config.multi_clock_audit_stride > 0U &&
                                  ((step + 1U) % config.multi_clock_audit_stride) == 0U));
                        if (run_clock_audit) {
                            current_verb = "MultiClockTimeEntity";
                            ContractTargetScope const clk_scope =
                                    time_tracker.executeRandomClockMintStep(session, aux_rng);
                            captureIdentitySnapshotInto(*session.dm, next_snapshot);
                            verifyContractTransitionInto(
                                    IdentityContract::PureMint,
                                    clk_scope,
                                    session.current_snapshot,
                                    next_snapshot,
                                    session.ledger,
                                    step_ver);
                            std::swap(session.current_snapshot, next_snapshot);

                            if (auto clk_err = time_tracker.verifyInvariants(session)) {
                                step_ver.violations.push_back(std::move(*clk_err));
                            }
                            ++out.multi_clock_audits_run;

                            if (!step_ver.ok()) {
                                step_ver.operation_label = clk_scope.operation_label;
                                std::vector<std::string> formatted_trace;
                                formatted_trace.reserve(seed_trace.size() + 1U);
                                for (TraceRecord const & tr: seed_trace) {
                                    formatted_trace.push_back(formatTraceRecord(tr));
                                }
                                formatted_trace.push_back(clk_scope.operation_label);
                                record_dedup_failure(
                                        seed,
                                        step,
                                        "MultiClockTimeEntity",
                                        "clock_audit",
                                        step_ver.formatReport(),
                                        build_swarm_methods_for_failure(),
                                        std::move(formatted_trace));
                                seed_failed = true;
                                break;
                            }
                        }
                    }
                } catch (std::exception const & ex) {
                    std::vector<std::string> formatted_trace;
                    formatted_trace.reserve(seed_trace.size());
                    for (TraceRecord const & tr: seed_trace) {
                        formatted_trace.push_back(formatTraceRecord(tr));
                    }
                    record_dedup_failure(
                            seed,
                            current_step,
                            current_verb,
                            "exception",
                            std::string{"[UncaughtException] "} + ex.what(),
                            build_swarm_methods_for_failure(),
                            std::move(formatted_trace));
                    seed_failed = true;
                }

                if (seed_failed) {
                    continue;
                }

                ++out.seeds_completed;
            }
        }
    };

    if (num_workers == 1U) {
        run_worker_slice(0U);
    } else {
        std::vector<std::thread> threads;
        threads.reserve(num_workers);
        for (std::size_t w = 0; w < num_workers; ++w) {
            threads.emplace_back(run_worker_slice, w);
        }
        for (std::thread & th: threads) {
            th.join();
        }
    }

    MethodFuzzRunReport report;
    for (WorkerSliceResult & wr: worker_results) {
        report.seeds_completed += wr.seeds_completed;
        report.swarm_seeds_executed += wr.swarm_seeds_executed;
        report.total_operations_executed += wr.total_operations_executed;
        report.live_invariant_audits_run += wr.live_invariant_audits_run;
        report.cow_views_pinned += wr.cow_views_pinned;
        report.cow_view_verifications_run += wr.cow_view_verifications_run;
        report.multi_clock_audits_run += wr.multi_clock_audits_run;
        for (std::size_t ci = 0; ci < wr.contract_counts.size(); ++ci) {
            if (wr.contract_counts[ci] > 0U) {
                report.executions_by_contract[static_cast<IdentityContract>(ci)] +=
                        wr.contract_counts[ci];
            }
        }
        for (auto const & [mk, cnt]: wr.method_histogram) {
            report.executions_by_qualified_method[std::string(mk.type_name) + "::" +
                                                  std::string(mk.method_name)] += cnt;
        }
    }

    if (!shared_unique_failures.empty()) {
        std::ranges::sort(
                shared_unique_failures,
                [](TestStochastic::DeduplicatedSeedFailure const & a,
                   TestStochastic::DeduplicatedSeedFailure const & b) {
                    return a.first_seed < b.first_seed;
                });
        report.ok = false;
        report.failing_seed = shared_unique_failures.front().first_seed;
        report.failing_step = shared_unique_failures.front().failing_step;
        report.failure_report = shared_unique_failures.front().failure_report;
        report.failing_seed_trace = shared_unique_failures.front().failing_seed_trace;
        report.failing_seed_swarm_methods = shared_unique_failures.front().active_swarm_verbs;
        report.unique_failures = std::move(shared_unique_failures);
    }

    auto const t_end = std::chrono::steady_clock::now();
    report.elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
    return report;
}

}// namespace Neuralyzer::Entity::OracleV2
