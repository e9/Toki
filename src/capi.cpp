#include "toki.h"
#include "capi_common.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <vector>

namespace {
using namespace tsume;
using namespace toki_capi;

constexpr const char* kVersion = "toki-capi 1.0.0";
constexpr std::size_t kSearchStackSize = 16u * 1024 * 1024;

std::atomic<bool> g_running{false};
std::atomic<bool> g_cancelled{false};
std::atomic<uint64_t> g_progress_nodes{0};
std::atomic<uint64_t> g_progress_elapsed_ms{0};
std::atomic<uint32_t> g_progress_best_mate_len{0};
std::atomic<uint32_t> g_progress_phase{0};

std::mutex g_pv_mutex;
std::string g_progress_pv;

std::mutex g_solver_mutex;
int g_solver_hash_mib = 0;
std::unique_ptr<Solver> g_solver;

struct RunningGuard {
    ~RunningGuard() { g_running.store(false, std::memory_order_release); }
};

void set_progress_pv(std::span<const Move> pv) {
    std::string joined;
    for (std::size_t i = 0; i < pv.size(); ++i) {
        if (i) joined += ' ';
        joined += pv[i].usi();
    }
    std::lock_guard<std::mutex> lock(g_pv_mutex);
    g_progress_pv = std::move(joined);
}

void reset_progress() {
    g_progress_nodes.store(0, std::memory_order_relaxed);
    g_progress_elapsed_ms.store(0, std::memory_order_relaxed);
    g_progress_best_mate_len.store(0, std::memory_order_relaxed);
    g_progress_phase.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_pv_mutex);
    g_progress_pv.clear();
}

void copy_cstr(char* dst, std::size_t dst_size, std::string_view src) {
    if (!dst || dst_size == 0) return;
    const std::size_t n = std::min(src.size(), dst_size - 1);
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

char* dup_cstr(const std::string& s) {
    char* buf = static_cast<char*>(std::malloc(s.size() + 1));
    if (!buf) return nullptr;
    std::memcpy(buf, s.data(), s.size() + 1);
    return buf;
}

// Runs `fn` on a dedicated pthread with a 16 MiB stack so mobile worker
// threads (512 KB on iOS, ~1 MB on Android) never stack-overflow on deep mates.
void run_with_large_stack(const std::function<void()>& fn) {
    struct Payload {
        const std::function<void()>* fn;
        std::exception_ptr ex;
    };
    Payload payload{&fn, nullptr};

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        fn();
        return;
    }
    pthread_attr_setstacksize(&attr, kSearchStackSize);

    pthread_t th{};
    const int rc = pthread_create(&th, &attr, [](void* arg) -> void* {
        auto* p = static_cast<Payload*>(arg);
        try {
            (*p->fn)();
        } catch (...) {
            p->ex = std::current_exception();
        }
        return nullptr;
    }, &payload);
    pthread_attr_destroy(&attr);

    if (rc != 0) {
        fn();
        return;
    }
    pthread_join(th, nullptr);
    if (payload.ex) std::rethrow_exception(payload.ex);
}

int clamp_hash_mib(uint64_t mb) {
    if (mb == 0) return 64;
    return static_cast<int>(std::clamp<uint64_t>(mb, 16, MaxHashMiB));
}

Solver& ensure_solver(int hash_mib) {
    if (!g_solver || g_solver_hash_mib != hash_mib) {
        g_solver.reset();
        g_solver = std::make_unique<Solver>(hash_mib);
        g_solver_hash_mib = hash_mib;
    }
    return *g_solver;
}

const char* classify_status(
    const Analysis& a,
    bool cancelled,
    uint32_t time_limit_ms,
    uint64_t elapsed_ms
) {
    if (a.status == Status::Mate) return "mate";
    if (a.status == Status::NoMate) return "no-mate";
    if (cancelled) return "cancelled";
    if (time_limit_ms > 0 && elapsed_ms >= time_limit_ms) return "timeout";
    if (a.stopped == "time") return "timeout";
    if (a.stopped == "cancelled") return "cancelled";
    return "unknown";
}

}  // namespace

extern "C" {

char* toki_analyze_json(const char* query, const toki_options_t* options) {
    return toki_analyze_excluding_json(query, nullptr, options);
}

char* toki_analyze_excluding_json(
    const char* query,
    const char* excluded_root_moves,
    const toki_options_t* options
) {
    if (!query) {
        return dup_cstr(serialize_error_json("invalid-position", 1, "null query"));
    }

    bool expected = false;
    if (!g_running.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return dup_cstr(serialize_error_json("busy", 2, "solver is busy"));
    }
    RunningGuard guard;
    g_cancelled.store(false, std::memory_order_release);
    reset_progress();

    const int hash_mib = clamp_hash_mib(options ? options->memory_mb : 64);
    const uint32_t time_limit_ms = options ? options->time_limit_ms : 0;
    const uint32_t opt_limit = (options && options->optimal_limit > 0)
                                   ? std::clamp<uint32_t>(options->optimal_limit, 1, MaxPly - 1)
                                   : 17;
    const auto excluded = excluded_root_moves ? split_whitespace(excluded_root_moves)
                                              : std::vector<std::string>{};

    const auto started = std::chrono::steady_clock::now();
    try {
        const ParsedQuery q = parse_query(query);

        Options opt;
        opt.hash = hash_mib;
        opt.optimal = (options ? (options->optimal != 0) : true) && excluded.empty();
        opt.limit = static_cast<int>(opt_limit);
        opt.complete = (options ? (options->complete != 0) : false) && excluded.empty();
        opt.thematic = options ? (options->thematic != 0) : false;
        opt.historical = options ? (options->historical != 0) : false;

        Limits limits;
        limits.millis = time_limit_ms;
        limits.stop = &g_cancelled;

        Reporter reporter = [&](Phase phase, const Stats& stats, const Progress&,
                                std::span<const Move> pv, const Analysis& cur) {
            const auto ms = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count());
            g_progress_nodes.store(stats.nodes, std::memory_order_relaxed);
            g_progress_elapsed_ms.store(ms, std::memory_order_relaxed);
            g_progress_phase.store(phase_code(phase), std::memory_order_relaxed);
            const auto best_len = !cur.line.pv.empty() ? cur.line.pv.size() : pv.size();
            g_progress_best_mate_len.store(static_cast<uint32_t>(best_len), std::memory_order_relaxed);
            set_progress_pv(!cur.line.pv.empty() ? std::span<const Move>(cur.line.pv) : pv);
        };

        Analysis analysis;
        run_with_large_stack([&] {
            std::lock_guard<std::mutex> lock(g_solver_mutex);
            Solver& solver = ensure_solver(hash_mib);
            analysis = run_with_exclusions(solver, q, excluded, opt, limits, reporter);
        });

        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        const bool was_cancelled = g_cancelled.load(std::memory_order_acquire);
        const char* st = classify_status(analysis, was_cancelled, time_limit_ms, elapsed_ms);
        return dup_cstr(serialize_analysis_json(st, analysis, q.turn, elapsed_ms));
    } catch (const std::invalid_argument& e) {
        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        return dup_cstr(serialize_error_json("invalid-position", 3, e.what(), elapsed_ms));
    } catch (const std::exception& e) {
        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        return dup_cstr(serialize_error_json("error", 4, e.what(), elapsed_ms));
    } catch (...) {
        return dup_cstr(serialize_error_json("error", 5, "unknown error"));
    }
}

void toki_free_string(char* str) {
    std::free(str);
}

void toki_cancel(void) {
    g_cancelled.store(true, std::memory_order_release);
}

void toki_clear_cache(void) {
    if (g_running.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_solver_mutex);
    g_solver.reset();
    g_solver_hash_mib = 0;
}

void toki_shutdown(void) {
    g_cancelled.store(true, std::memory_order_release);
    if (!g_running.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_solver_mutex);
        g_solver.reset();
        g_solver_hash_mib = 0;
    }
}

const char* toki_version(void) {
    return kVersion;
}

uint64_t toki_progress_nodes(void) {
    return g_progress_nodes.load(std::memory_order_relaxed);
}

uint64_t toki_progress_elapsed_ms(void) {
    return g_progress_elapsed_ms.load(std::memory_order_relaxed);
}

uint32_t toki_progress_best_mate_length(void) {
    return g_progress_best_mate_len.load(std::memory_order_relaxed);
}

uint32_t toki_progress_phase(void) {
    return g_progress_phase.load(std::memory_order_relaxed);
}

void toki_progress_pv(char* buf, uint32_t buf_size) {
    std::lock_guard<std::mutex> lock(g_pv_mutex);
    copy_cstr(buf, buf_size, g_progress_pv);
}

}  // extern "C"
