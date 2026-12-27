#include "core/aob_scanner.hpp"
#include "core/config.hpp"
#include "core/supply_window.hpp"
#include "core/budget_trial.hpp"
#include "core/conflict_guard.hpp"
#include "core/crash_guard.hpp"
#include "core/offset_resolver.hpp"
#include "core/phase2_caches.hpp"
#include "core/phase3_pacing.hpp"
#include "core/phase4_leaves.hpp"
#include "core/power_guard.hpp"
#include "profiling/trace_profiler.hpp"
#include "threading/topology.hpp"
#include "threading/work_stealing_pool.hpp"

#include <zlib-ng.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) check((expr), #expr, __LINE__)

void test_aob_scanner() {
    std::cout << "[TEST] AobScanner...\n";
    const std::vector<uint8_t> buf = {
        0x90, 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20,
        0xCC, 0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x30
    };

    // Unique match with wildcard
    auto p1 = hoi4mt::core::parse_aob_pattern("48 89 5C 24 08 57 ?? 83 EC 20");
    EXPECT(p1.has_value());
    auto r1 = hoi4mt::core::scan_buffer_unique(buf, 0x1000, *p1);
    EXPECT(r1.is_unique());
    EXPECT(r1.address == 0x1001);

    // Ambiguous match (2 hits) must be rejected by is_unique()
    auto p2 = hoi4mt::core::parse_aob_pattern("48 89 5C 24 ?? 57 48 83 EC ??");
    EXPECT(p2.has_value());
    auto r2 = hoi4mt::core::scan_buffer_unique(buf, 0x1000, *p2);
    EXPECT(!r2.is_unique());
    EXPECT(r2.match_count == 2);

    // Non-matching pattern
    auto p3 = hoi4mt::core::parse_aob_pattern("DE AD BE EF");
    EXPECT(p3.has_value());
    auto r3 = hoi4mt::core::scan_buffer_unique(buf, 0x1000, *p3);
    EXPECT(!r3.is_unique());
    EXPECT(r3.match_count == 0);
}

void test_topology() {
    std::cout << "[TEST] CpuTopology...\n";
    hoi4mt::core::ThreadingConfig cfg{};
    auto topo = hoi4mt::threading::CpuTopology::detect(cfg);
    std::cout << "  Detected: " << topo.format_summary() << "\n";
    EXPECT(topo.total_logical_cpus >= 1);
    EXPECT(topo.total_physical_cores >= 1);
    EXPECT(!topo.worker_cpus.empty());
    const uint32_t rec = topo.recommended_worker_count(cfg);
    std::cout << "  Recommended worker count: " << rec << "\n";
    EXPECT(rec >= 3 && rec <= 16);
}

void test_work_stealing_pool() {
    std::cout << "[TEST] WorkStealingPool (parallel_for + heavy-tail + DAG)...\n";
    hoi4mt::core::ThreadingConfig cfg{};
    auto topo = hoi4mt::threading::CpuTopology::detect(cfg);
    hoi4mt::threading::WorkStealingPool pool(4, topo.worker_cpus, 40, true);

    // 1. Deterministic parallel_for sum across 100,000 items (each index written once -> race-free)
    constexpr int32_t N = 100000;
    std::vector<int64_t> out(N, 0);
    pool.parallel_for(0, N, 4, [&](int32_t b, int32_t e) {
        for (int32_t i = b; i < e; ++i) {
            out[i] = static_cast<int64_t>(i) * 3 + 7;
        }
    });
    for (int32_t i = 0; i < N; ++i) {
        if (out[i] != static_cast<int64_t>(i) * 3 + 7) {
            EXPECT(false);
            break;
        }
    }

    // 2. Vic3-style DAG dependency ordering verification:
    //    Node 0 (Weather)  & Node 1 (Air) & Node 2 (Navy) run in parallel
    //    Node 3 (CountryParallel) depends on {0, 1}
    //    Node 4 (Supply) depends on {1, 2}
    //    Node 5 (Commit) depends on {3, 4}
    std::atomic<int> order_clock{ 0 };
    int finish_time[6]{};
    std::vector<hoi4mt::threading::WorkStealingPool::DagNode> dag = {
        { "Weather",         [&]() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); finish_time[0] = ++order_clock; }, {} },
        { "Air",             [&]() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); finish_time[1] = ++order_clock; }, {} },
        { "Navy",            [&]() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); finish_time[2] = ++order_clock; }, {} },
        { "CountryParallel", [&]() { finish_time[3] = ++order_clock; }, { 0, 1 } },
        { "Supply",          [&]() { finish_time[4] = ++order_clock; }, { 1, 2 } },
        { "Commit",          [&]() { finish_time[5] = ++order_clock; }, { 3, 4 } },
    };
    pool.execute_dag(dag);
    EXPECT(finish_time[3] > finish_time[0] && finish_time[3] > finish_time[1]);
    EXPECT(finish_time[4] > finish_time[1] && finish_time[4] > finish_time[2]);
    EXPECT(finish_time[5] > finish_time[3] && finish_time[5] > finish_time[4]);
    EXPECT(order_clock.load() == 6);
}

void test_crash_guard_and_config() {
    std::cout << "[TEST] CrashGuard state machine & Config TOML...\n";
    const auto tmp = std::filesystem::temp_directory_path() / "hoi4mt_unit_test_tmp";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    // Test CrashGuard state file persistence
    const auto state_path = tmp / "session_state.txt";
    hoi4mt::core::CrashGuard::write_state_file(state_path, { true, 1 });
    auto st = hoi4mt::core::CrashGuard::read_state_file(state_path);
    EXPECT(st.dirty == true);
    EXPECT(st.consecutive_crashes == 1);

    // Test Config write default + reload
    const auto cfg_path = tmp / "hoi4mt.toml";
    std::string warn;
    auto c1 = hoi4mt::core::Config::load_or_create(cfg_path, warn);
    EXPECT(warn.empty());
    EXPECT(std::filesystem::exists(cfg_path));
    EXPECT(c1.allocator.enable_mimalloc == true);
    EXPECT(c1.threading.parallel_for_chunks_per_thread == 4);

    // Test malformed TOML graceful fallback
    const auto bad_path = tmp / "bad.toml";
    {
        std::ofstream bad(bad_path);
        bad << "[general\nbroken == =\n";
    }
    auto c2 = hoi4mt::core::Config::load_or_create(bad_path, warn);
    EXPECT(!warn.empty());
    EXPECT(c2.general.enabled == true);

    std::filesystem::remove_all(tmp, ec);
}

void test_trace_profiler() {
    std::cout << "[TEST] TraceProfiler & Chrome Trace JSON export...\n";
    const auto tmp = std::filesystem::temp_directory_path() / "hoi4mt_trace_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);

    auto& prof = hoi4mt::profiling::TraceProfiler::instance();
    prof.init(true, true, 4096, 100, tmp);

    for (int i = 0; i < 24; ++i) {
        const int64_t t0 = hoi4mt::profiling::TraceProfiler::qpc_now();
        prof.record_scope("DoCountryHourlyUpdates", t0, t0 + 1500);
        prof.record_hourly_tick(t0, t0 + 2000);
    }
    const int64_t d0 = hoi4mt::profiling::TraceProfiler::qpc_now();
    prof.record_daily_tick(d0, d0 + 10000);

    auto h = prof.compute_hourly_summary();
    auto d = prof.compute_daily_summary();
    EXPECT(h.count == 24);
    EXPECT(d.count == 1);

    const auto trace_file = tmp / "test_trace.json";
    EXPECT(prof.export_chrome_trace(trace_file));
    EXPECT(std::filesystem::exists(trace_file));
    EXPECT(std::filesystem::file_size(trace_file) > 200);

    prof.shutdown();
    std::filesystem::remove_all(tmp, ec);
}

void test_phase2_caches() {
    std::cout << "[TEST] Phase 2 DirectMappedEpochCache & AtomicEmaTable...\n";
    hoi4mt::core::DirectMappedEpochCache<int32_t, 4096> cache;
    int32_t out = 0;

    // Empty miss
    EXPECT(!cache.lookup(1, 0x12345678, 42, out));

    // Store and hit in same epoch
    cache.store(1, 0x12345678, 42, -1);
    EXPECT(cache.lookup(1, 0x12345678, 42, out) && out == -1);

    // Epoch bump immediately invalidates without clearing array
    EXPECT(!cache.lookup(2, 0x12345678, 42, out));
    cache.store(2, 0x12345678, 42, 2);
    EXPECT(cache.lookup(2, 0x12345678, 42, out) && out == 2);

    // Concurrent multi-threaded stress on AtomicEmaTable
    hoi4mt::core::AtomicEmaTable<4096> ema;
    hoi4mt::threading::WorkStealingPool pool(4, {}, 20, false);
    pool.parallel_for(0, 512, 4, [&](int32_t b, int32_t e) {
        for (int32_t i = b; i < e; ++i) {
            const uintptr_t key = 0x100000ULL + static_cast<uintptr_t>(i) * 64ULL;
            for (int r = 0; r < 10; ++r) {
                ema.update(key, static_cast<uint64_t>((i + 1) * 100));
            }
        }
    });
    for (int32_t i = 0; i < 512; ++i) {
        const uintptr_t key = 0x100000ULL + static_cast<uintptr_t>(i) * 64ULL;
        const uint64_t val = ema.get(key);
        EXPECT(val == static_cast<uint64_t>((i + 1) * 100));
    }
}

void test_phase3_pacing_and_dag() {
    std::cout << "[TEST] Phase 3 Speed-5 Frame Pacing & Air/Navy DAG...\n";
    hoi4mt::core::Phase3Config cfg{};
    cfg.enable_speed5_frame_pacing = true;
    cfg.speed5_frame_budget_ms = 32.0;
    cfg.speed5_max_ticks_per_frame = 4;
    cfg.stop_batch_on_daily = true;
    cfg.speed5_alert_interval_ms = 100;

    hoi4mt::core::Speed5FrameState ok_state{};
    ok_state.num_players = 1;
    ok_state.game_speed = 4;
    ok_state.is_paused = false;
    ok_state.is_modal_blocked = false;
    ok_state.input_pending = false;
    ok_state.tick_advanced = true;
    ok_state.daily_occurred = false;

    using StopReason = hoi4mt::core::Speed5PacingDecision::StopReason;

    // 1. Nominal continuation within frame budget (13ms + 13ms <= 32ms)
    auto d1 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 13.0, 13.0, ok_state);
    EXPECT(d1.should_continue && d1.reason == StopReason::Continue);

    // 2. Budget exceeded (26ms + 13ms > 32ms) -> yields to render cleanly
    auto d2 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 2, 26.0, 13.0, ok_state);
    EXPECT(!d2.should_continue && d2.reason == StopReason::BudgetExceeded);

    // 3. Max ticks per frame cap reached
    auto d3 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 4, 8.0, 2.0, ok_state);
    EXPECT(!d3.should_continue && d3.reason == StopReason::MaxTicksReached);

    // 4. Multiplayer must ALWAYS abort batching
    auto mp_state = ok_state;
    mp_state.num_players = 2;
    auto d4 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, mp_state);
    EXPECT(!d4.should_continue && d4.reason == StopReason::NotSingleplayer);

    // 5. Speed 1-4 must abort
    auto spd4_state = ok_state;
    spd4_state.game_speed = 3;
    auto d5 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, spd4_state);
    EXPECT(!d5.should_continue && d5.reason == StopReason::NotSpeed5);

    // 6. Pause or modal dialog must immediately abort
    auto pause_state = ok_state;
    pause_state.is_paused = true;
    auto d6 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, pause_state);
    EXPECT(!d6.should_continue && d6.reason == StopReason::PausedOrModal);

    auto modal_state = ok_state;
    modal_state.is_modal_blocked = true;
    auto d6b = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, modal_state);
    EXPECT(!d6b.should_continue && d6b.reason == StopReason::PausedOrModal);

    // 7. Pending keyboard/mouse input must yield with zero latency
    auto inp_state = ok_state;
    inp_state.input_pending = true;
    auto d7 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, inp_state);
    EXPECT(!d7.should_continue && d7.reason == StopReason::InputPending);

    // 8. DailyUpdate boundary stops batch so 00:00 spikes never stack
    auto day_state = ok_state;
    day_state.daily_occurred = true;
    auto d8 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, day_state);
    EXPECT(!d8.should_continue && d8.reason == StopReason::DailyBoundary);

    // 9. Non-advancing tick aborts cleanly
    auto noop_state = ok_state;
    noop_state.tick_advanced = false;
    auto d9 = hoi4mt::core::evaluate_speed5_next_tick(cfg, 1, 5.0, 5.0, noop_state);
    EXPECT(!d9.should_continue && d9.reason == StopReason::TickDidNotAdvance);

    // 10. Alert throttling policy (throttles only SP Speed 5 unpaused no-input within interval)
    EXPECT(!hoi4mt::core::should_throttle_alert_update(cfg, ok_state, 1000, 0, 1000));
    EXPECT(hoi4mt::core::should_throttle_alert_update(cfg, ok_state, 1500, 1000, 1000));
    EXPECT(!hoi4mt::core::should_throttle_alert_update(cfg, ok_state, 2000, 1000, 1000));
    EXPECT(!hoi4mt::core::should_throttle_alert_update(cfg, pause_state, 1500, 1000, 1000));
    EXPECT(!hoi4mt::core::should_throttle_alert_update(cfg, inp_state, 1500, 1000, 1000));
    EXPECT(!hoi4mt::core::should_throttle_alert_update(cfg, mp_state, 1500, 1000, 1000));

    // 11. 1-worker mimalloc-initialized WorkStealingPool concurrent Air||Navy pre-launch/join test
    hoi4mt::threading::WorkStealingPool dag_pool(1, {}, 0, false, true);
    std::atomic<int> air_runs{ 0 };
    std::atomic<int> navy_runs{ 0 };
    for (int day = 0; day < 30; ++day) {
        std::atomic<uint32_t> done{ 0 };
        dag_pool.submit([&]() {
            navy_runs.fetch_add(1, std::memory_order_relaxed);
            done.store(1, std::memory_order_release);
        });
        air_runs.fetch_add(1, std::memory_order_relaxed);
        while (done.load(std::memory_order_acquire) == 0) {
            std::this_thread::yield();
        }
    }
    EXPECT(air_runs.load() == 30 && navy_runs.load() == 30);

    // 12. Focus branch composite key uniqueness (flag 0 vs flag 1 for same branch & country tag)
    hoi4mt::core::DirectMappedEpochCache<uint8_t, 4096> br_cache;
    uint8_t val = 0;
    const uint64_t k0 = (static_cast<uint64_t>(17u) << 8) | 0u;
    const uint64_t k1 = (static_cast<uint64_t>(17u) << 8) | 1u;
    br_cache.store(1, 0xCAFE0000, k0, 1);
    br_cache.store(1, 0xCAFE0000, k1, 0);
    EXPECT(br_cache.lookup(1, 0xCAFE0000, k0, val) && val == 1);
    EXPECT(br_cache.lookup(1, 0xCAFE0000, k1, val) && val == 0);
}

void test_phase4_conflict_and_offsets() {
    std::cout << "[TEST] Phase 4 ConflictGuard & Zydis 4D OffsetResolver...\n";
    const auto tmp = std::filesystem::temp_directory_path() / "hoi4mt_p4_conflict_tmp";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "plugins", ec);

    // 1. Clean game dir -> no conflict
    auto r0 = hoi4mt::core::detect_conflicting_perf_plugins(tmp, false);
    EXPECT(!r0.conflict_found);

    // 2. Presence of plugins/hoi4_perf_accel.dll -> triggers conflict guard!
    {
        std::ofstream f(tmp / "plugins" / "hoi4_perf_accel.dll");
        f << "dummy";
    }
    auto r1 = hoi4mt::core::detect_conflicting_perf_plugins(tmp, false);
    EXPECT(r1.conflict_found && r1.conflicting_name == "hoi4_perf_accel.dll");
    std::filesystem::remove_all(tmp, ec);

    // 3. Prologue hook detection
    const uint8_t jmp_rel[6] = { 0xE9, 0x11, 0x22, 0x33, 0x44, 0x90 };
    const uint8_t jmp_ind[6] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
    const uint8_t normal_pro[6] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57 };
    EXPECT(hoi4mt::core::is_prologue_already_hooked(jmp_rel));
    EXPECT(hoi4mt::core::is_prologue_already_hooked(jmp_ind));
    EXPECT(!hoi4mt::core::is_prologue_already_hooked(normal_pro));

    // 4. Zydis OffsetResolver: shifted offsets simulating future HOI4 v1.21+ patch!
    // Synthetic CTaskWorker::ThreadEntry with shifted offsets: index=+0x40, priority=+0x44
    const uint8_t worker_code[] = {
        0x48, 0x8B, 0xD9,                   // mov rbx, rcx
        0x8B, 0x51, 0x40,                   // mov edx, dword ptr [rcx + 0x40]
        0xE8, 0x00, 0x00, 0x00, 0x00,       // call +0
        0x8B, 0x4B, 0x44,                   // mov ecx, dword ptr [rbx + 0x44]
        0xC3                                // ret
    };
    auto we = hoi4mt::core::OffsetResolver::extract_worker_entry_offsets(worker_code, sizeof(worker_code), 0x140001000);
    EXPECT(we.has_value() && we->worker_index == 0x40 && we->worker_priority == 0x44);

    // Synthetic CTaskWorker::Sleep with shifted state=+0xA8
    const uint8_t sleep_code[] = {
        0x80, 0xBB, 0xA8, 0x00, 0x00, 0x00, 0x02, // cmp byte ptr [rbx + 0xA8], 2
        0x74, 0x01,                               // je +1
        0xC3
    };
    auto ws = hoi4mt::core::OffsetResolver::extract_wake_signal_state_offset(sleep_code, sizeof(sleep_code), 0x140002000);
    EXPECT(ws.has_value() && *ws == 0xA8);

    // Synthetic CGameState::UpdateSpeedTimer with shifted speed=+0x4C4
    const uint8_t speed_code[] = {
        0x48, 0x8B, 0xF1,                         // mov rsi, rcx
        0x8B, 0x81, 0xC4, 0x04, 0x00, 0x00,       // mov eax, dword ptr [rcx + 0x4C4]
        0xC3
    };
    auto sp = hoi4mt::core::OffsetResolver::extract_gamestate_speed_offset(speed_code, sizeof(speed_code), 0x140003000);
    EXPECT(sp.has_value() && *sp == 0x4C4);

    // Synthetic CTickCommand::Execute with shifted num_players=+0x110
    const uint8_t tick_code[] = {
        0xCC,                                     // int3 (must skip assert traps!)
        0x83, 0xBD, 0x10, 0x01, 0x00, 0x00, 0x01, // cmp dword ptr [rbp + 0x110], 1
        0x7E, 0x05,                               // jle +5
        0xC3
    };
    auto np = hoi4mt::core::OffsetResolver::extract_gamestate_num_players_offset(tick_code, sizeof(tick_code), 0x140004000);
    EXPECT(np.has_value() && *np == 0x110);

    // Synthetic CInGameIdler::Idle with shifted is_paused=+0x6D1, modal=+0x6D4 before call UpdateSpeedTimer
    const uint64_t idle_addr = 0x140005000ULL;
    const uint64_t timer_addr = 0x140006000ULL;
    uint8_t idler_code[] = {
        0x41, 0x80, 0xBD, 0xD1, 0x06, 0x00, 0x00, 0x00, // cmp byte ptr [r13 + 0x6D1], 0
        0x75, 0x10,                                     // jne +16
        0x41, 0x80, 0xBD, 0xD4, 0x06, 0x00, 0x00, 0x00, // cmp byte ptr [r13 + 0x6D4], 0
        0x75, 0x06,                                     // jne +6
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // call timer_addr (patched below)
        0xC3
    };
    const int32_t rel_timer = static_cast<int32_t>(timer_addr - (idle_addr + 20 + 5));
    std::memcpy(idler_code + 21, &rel_timer, 4);
    auto idp = hoi4mt::core::OffsetResolver::extract_idler_pause_offsets(idler_code, sizeof(idler_code), idle_addr, timer_addr);
    EXPECT(idp.has_value() && idp->is_paused == 0x6D1 && idp->modal_paused == 0x6D4);

    // Synthetic CGameState::DailyUpdate with shifted navy_mgr=+0x6A8 before call NavyDaily
    const uint64_t daily_addr = 0x140007000ULL;
    const uint64_t navy_addr = 0x140008000ULL;
    uint8_t daily_code[] = {
        0x49, 0x8D, 0x8D, 0xA8, 0x06, 0x00, 0x00, // lea rcx, [r13 + 0x6A8]
        0x48, 0x8B, 0xC8,                         // mov rcx, rax
        0xE8, 0x00, 0x00, 0x00, 0x00,             // call navy_addr
        0xC3
    };
    const int32_t rel_navy = static_cast<int32_t>(navy_addr - (daily_addr + 10 + 5));
    std::memcpy(daily_code + 11, &rel_navy, 4);
    auto nv = hoi4mt::core::OffsetResolver::extract_gamestate_navy_mgr_offset(daily_code, sizeof(daily_code), daily_addr, navy_addr);
    EXPECT(nv.has_value() && *nv == 0x6A8);
}

void test_phase4_zlib_ng_roundtrip() {
    std::cout << "[TEST] Phase 4A zlib-ng v" << zlibng_version() << " RFC-1950/1952 streaming roundtrip...\n";
    // Build realistic HOI4-like structured save text (~256 KB)
    std::string payload;
    payload.reserve(262144);
    for (int i = 0; i < 4096; ++i) {
        payload += "province={ id=";
        payload += std::to_string(i + 1);
        payload += " controller=\"GER\" supply_flow=12.450 buildings={ infrastructure=5 } }\n";
    }

    for (int wbits : { 15, -15, 31 }) {
        // Compress with zng_deflate
        zng_stream ds{};
        EXPECT(zng_deflateInit2(&ds, 6, Z_DEFLATED, wbits, 8, Z_DEFAULT_STRATEGY) == Z_OK);
        std::vector<uint8_t> comp(payload.size() + 4096);
        ds.next_in = reinterpret_cast<const uint8_t*>(payload.data());
        ds.avail_in = static_cast<uint32_t>(payload.size());
        ds.next_out = comp.data();
        ds.avail_out = static_cast<uint32_t>(comp.size());
        EXPECT(zng_deflate(&ds, Z_FINISH) == Z_STREAM_END);
        const size_t comp_len = ds.total_out;
        EXPECT(zng_deflateEnd(&ds) == Z_OK);
        EXPECT(comp_len > 0 && comp_len < payload.size() / 4);

        // Decompress with zng_inflate in small 4KB chunks to test streaming boundaries
        zng_stream is{};
        EXPECT(zng_inflateInit2(&is, wbits) == Z_OK);
        std::vector<uint8_t> decomp(payload.size() + 16);
        size_t in_pos = 0;
        size_t out_pos = 0;
        int rc = Z_OK;
        while (rc != Z_STREAM_END) {
            if (is.avail_in == 0 && in_pos < comp_len) {
                const size_t chunk = std::min<size_t>(4096, comp_len - in_pos);
                is.next_in = comp.data() + in_pos;
                is.avail_in = static_cast<uint32_t>(chunk);
                in_pos += chunk;
            }
            is.next_out = decomp.data() + out_pos;
            is.avail_out = static_cast<uint32_t>(decomp.size() - out_pos);
            rc = zng_inflate(&is, Z_NO_FLUSH);
            out_pos = is.total_out;
            EXPECT(rc == Z_OK || rc == Z_STREAM_END);
        }
        EXPECT(zng_inflateEnd(&is) == Z_OK);
        EXPECT(out_pos == payload.size());
        EXPECT(std::memcmp(decomp.data(), payload.data(), payload.size()) == 0);
    }
}

void test_phase4_leaf_simd_exactness() {
    std::cout << "[TEST] Phase 4B CPUID Dispatch + Modifier SSE2/AVX2 + VarMap ASCII-IEQ exactness...\n";
    const bool avx2 = hoi4mt::core::cpu_has_avx2();
    std::cout << "  Runtime CPUID AVX2 support: " << (avx2 ? "YES" : "NO (SSE2 fallback)") << "\n";

    // 1. Exhaustive CModifier::GetValue search exactness across sizes 0..257
    for (int32_t sz : { 0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33, 64, 257 }) {
        std::vector<hoi4mt::core::ModifierEntry16> arr(static_cast<size_t>(sz));
        for (int32_t i = 0; i < sz; ++i) {
            arr[static_cast<size_t>(i)] = { static_cast<uint32_t>(i * 3 + 5), 0u, static_cast<int64_t>(i * 1000 - 500) };
        }
        const uint32_t max_q = static_cast<uint32_t>(sz * 3 + 10);
        for (uint32_t q = 0; q <= max_q; ++q) {
            const auto it = std::lower_bound(arr.begin(), arr.end(), q,
                [](const auto& e, uint32_t id) { return e.id < id; });
            const hoi4mt::core::ModifierEntry16* expected =
                (it != arr.end() && it->id == q) ? &(*it) : nullptr;

            const auto* r_sse2 = hoi4mt::core::modifier_find_entry_sse2(arr.data(), sz, q);
            if (r_sse2 != expected) { EXPECT(false); return; }
            if (avx2) {
                const auto* r_avx2 = hoi4mt::core::modifier_find_entry_avx2(arr.data(), sz, q);
                if (r_avx2 != expected) { EXPECT(false); return; }
            }
        }
    }

    // 2. Exhaustive ASCII case-insensitive equality & FNV-1a exactness across lengths 0..96 + tricky edge bytes!
    auto scalar_ieq = [](const char* a, const char* b, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            uint8_t ca = static_cast<uint8_t>(a[i]);
            uint8_t cb = static_cast<uint8_t>(b[i]);
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) return false;
        }
        return true;
    };

    // Edge-case test: '@' (0x40) vs '`' (0x60) MUST NOT match! '[' (0x5B) vs '{' (0x7B) MUST NOT match!
    const char edge_a[] = "@AZ[`az{\x80\xC1\xFF";
    const char edge_b[] = "@az[`AZ{\x80\xC1\xFF";
    const char edge_bad1[] = "`AZ[`az{\x80\xC1\xFF";
    const char edge_bad2[] = "@AZ{`az{\x80\xC1\xFF";
    EXPECT(hoi4mt::core::ascii_ieq_sse2(edge_a, edge_b, sizeof(edge_a) - 1));
    EXPECT(!hoi4mt::core::ascii_ieq_sse2(edge_a, edge_bad1, sizeof(edge_a) - 1));
    EXPECT(!hoi4mt::core::ascii_ieq_sse2(edge_a, edge_bad2, sizeof(edge_a) - 1));

    // Long string 0..96 byte sweep (both match and single-byte mismatch at every position!)
    std::string sa, sb;
    for (int i = 0; i < 96; ++i) {
        const char ch = static_cast<char>('A' + (i % 26));
        sa.push_back(ch);
        sb.push_back(static_cast<char>((i & 1) ? (ch + 32) : ch));
    }
    for (size_t len = 0; len <= 96; ++len) {
        EXPECT(hoi4mt::core::ascii_ieq_sse2(sa.data(), sb.data(), len) == true);
        if (avx2) {
            EXPECT(hoi4mt::core::ascii_ieq_avx2(sa.data(), sb.data(), len) == true);
        }
        // Check FNV-1a case-insensitivity parity
        EXPECT(hoi4mt::core::fnv1a_ascii_lower_32(sa.data(), len) ==
               hoi4mt::core::fnv1a_ascii_lower_32(sb.data(), len));

        if (len > 0) {
            std::string sc = sb;
            sc[len - 1] = '_'; // force mismatch on very last byte!
            EXPECT(hoi4mt::core::ascii_ieq_sse2(sa.data(), sc.data(), len) == scalar_ieq(sa.data(), sc.data(), len));
            if (avx2) {
                EXPECT(hoi4mt::core::ascii_ieq_avx2(sa.data(), sc.data(), len) == scalar_ieq(sa.data(), sc.data(), len));
            }
        }
    }

    // 3. ExactMathMemoCache hit/miss check + modifier_find_entry_branchless exhaustive check (with duplicates!)
    hoi4mt::core::ExactMathMemoCache<int64_t, int64_t, 1024> memo;
    int64_t out_v = 0;
    EXPECT(!memo.lookup(123456789LL, out_v));
    memo.store(123456789LL, 35136418LL);
    EXPECT(memo.lookup(123456789LL, out_v) && out_v == 35136418LL);

    for (int n = 0; n <= 65; ++n) {
        std::vector<hoi4mt::core::ModifierEntry16> dup_arr(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            // Intentional duplicate IDs every 3rd element to verify exact std::lower_bound first-match semantics
            dup_arr[static_cast<size_t>(i)] = { static_cast<uint32_t>((i / 2) * 5 + 10), 0u, static_cast<int64_t>(i * 100 + 7) };
        }
        for (uint32_t q = 0; q <= static_cast<uint32_t>((n / 2) * 5 + 20); ++q) {
            const auto* got = hoi4mt::core::modifier_find_entry_branchless(dup_arr.data(), n, q);
            auto it = std::lower_bound(dup_arr.begin(), dup_arr.end(), q,
                [](const auto& e, uint32_t id) { return e.id < id; });
            const hoi4mt::core::ModifierEntry16* expected = (it != dup_arr.end() && it->id == q) ? &(*it) : nullptr;
            EXPECT(got == expected);
        }
    }
}

} // namespace

int main() {
    {
        std::cout << "[TEST] Supply window\n";
        hoi4mt::core::SupplyWindow w;
        auto sample=[](int t){return hoi4mt::core::SupplySample{t,uint64_t(t*3),uint64_t(t*5),true,true};};
        for(int n=0;n<120;n++){
            w.begin(sample(0));w.mark(sample(2),12,1,627);
            w.begin(sample(3));w.mark(sample(4),9,1,50);EXPECT(!w.end(sample(5)));
            w.mark(sample(8),15,2,38);EXPECT(w.end(sample(10))==(n==119));
        }
        EXPECT(w.used==3 && w.sites[0].wall==240 && w.sites[1].wall==720 && w.sites[2].wall==240);
        EXPECT(w.sites[1].cpu==2160 && w.sites[1].cycles==3600 && w.sites[1].items==627*120);
        EXPECT(w.sites[1].peak==6 && w.depth==0);
        w={};w.begin(sample(0));
        for(unsigned j=1;j<=55;++j)w.mark(sample(j),j,0,0);
        EXPECT(w.used==48 && w.overflow==7);
    }
    {
        std::cout<<"[TEST] SpeedTrial crossover, exclusion, freeze\n";
        for(int faster:{60,100}){
            hoi4mt::core::BudgetTrial t;
            int64_t now=1;
            t.add(now,1000,true,true);
            for(int j=0;j<24;j++)t.add(now+=50,1000,j!=4,j==23);
            for(int j=0;j<24;j++)t.add(now+=j==5?3000:50,1000,true,j==23);
            EXPECT(t.rejected==2 && !t.days);
            for(int i=0;i<8;i++){
                EXPECT(t.budget()==t.sequence[i]);
                for(int j=1;j<=120;j++){
                    now+=(t.budget()==faster?50:70);
                    EXPECT(t.add(now,1000,true,j%24==0)==(j==120));
                }
            }
            EXPECT(t.winner==faster && t.budget()==faster);
            EXPECT(!t.add(now+1,1000,true,true) && t.block==8);
        }
    }
    test_aob_scanner();
    test_topology();
    test_work_stealing_pool();
    test_crash_guard_and_config();
    test_trace_profiler();
    test_phase2_caches();
    test_phase3_pacing_and_dag();
    test_phase4_conflict_and_offsets();
    test_phase4_zlib_ng_roundtrip();
    test_phase4_leaf_simd_exactness();

    if (g_failures == 0) {
        std::cout << "\nALL HOI4-MT UNIT TESTS PASSED!\n";
        return 0;
    }
    std::cerr << "\nFAILED TESTS: " << g_failures << "\n";
    return 1;
}
