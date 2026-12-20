#include "capi_common.hpp"
#include <emscripten/emscripten.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace tsume;
using namespace toki_capi;

int g_hash_mib = 0;
std::unique_ptr<Solver> g_solver;
std::string g_last_json;

Solver& ensure_solver(int hash_mib) {
    hash_mib = std::clamp(hash_mib, 16, 256);
    if (!g_solver || g_hash_mib != hash_mib) {
        g_solver.reset();
        g_solver = std::make_unique<Solver>(hash_mib);
        g_hash_mib = hash_mib;
    }
    return *g_solver;
}

EM_JS(void, js_report_progress, (
    const char* phase_ptr,
    double nodes,
    double elapsed_ms,
    int best_mate_len,
    const char* pv_ptr
), {
    if (typeof globalThis.__tokiProgress === 'function') {
        globalThis.__tokiProgress(
            UTF8ToString(phase_ptr),
            nodes,
            elapsed_ms,
            best_mate_len,
            UTF8ToString(pv_ptr)
        );
    }
});

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE
const char* toki_analyze(
    const char* query,
    const char* excluded_moves,
    int memory_mb,
    int time_limit_ms,
    int optimal,
    int optimal_limit,
    int complete,
    int thematic,
    int historical
) {
    const auto started = std::chrono::steady_clock::now();
    try {
        if (!query) {
            g_last_json = serialize_error_json("invalid-position", 1, "null query");
            return g_last_json.c_str();
        }
        const ParsedQuery q = parse_query(query);
        const int hash_mib = std::clamp(memory_mb > 0 ? memory_mb : 64, 16, 256);
        const auto excluded = excluded_moves ? split_whitespace(excluded_moves)
                                             : std::vector<std::string>{};

        Options opt;
        opt.hash = hash_mib;
        opt.optimal = (optimal != 0) && excluded.empty();
        opt.limit = std::clamp(optimal_limit > 0 ? optimal_limit : 17, 1, MaxPly - 1);
        opt.complete = (complete != 0) && excluded.empty();
        opt.thematic = (thematic != 0);
        opt.historical = (historical != 0);

        Limits limits;
        limits.millis = time_limit_ms > 0 ? time_limit_ms : 0;

        Reporter reporter = [&](Phase phase, const Stats& stats, const Progress&,
                                std::span<const Move> pv, const Analysis& cur) {
            const auto ms = static_cast<double>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count());
            const auto active_pv = !cur.line.pv.empty()
                                       ? std::span<const Move>(cur.line.pv)
                                       : pv;
            std::string pv_str;
            for (std::size_t i = 0; i < active_pv.size(); ++i) {
                if (i) pv_str += ' ';
                pv_str += active_pv[i].usi();
            }
            js_report_progress(
                phase_name(phase),
                static_cast<double>(stats.nodes),
                ms,
                static_cast<int>(active_pv.size()),
                pv_str.c_str()
            );
        };

        Solver& solver = ensure_solver(hash_mib);
        Analysis a = run_with_exclusions(solver, q, excluded, opt, limits, reporter);
        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());

        const char* st = "unknown";
        if (a.status == Status::Mate) st = "mate";
        else if (a.status == Status::NoMate) st = "no-mate";
        else if (time_limit_ms > 0 && elapsed_ms >= static_cast<uint64_t>(time_limit_ms)) st = "timeout";
        else if (a.stopped == "time") st = "timeout";

        g_last_json = serialize_analysis_json(st, a, q.turn, elapsed_ms);
        return g_last_json.c_str();
    } catch (const std::invalid_argument& e) {
        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        g_last_json = serialize_error_json("invalid-position", 3, e.what(), elapsed_ms);
        return g_last_json.c_str();
    } catch (const std::exception& e) {
        const auto elapsed_ms = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        g_last_json = serialize_error_json("error", 4, e.what(), elapsed_ms);
        return g_last_json.c_str();
    } catch (...) {
        g_last_json = serialize_error_json("error", 5, "unknown error");
        return g_last_json.c_str();
    }
}

EMSCRIPTEN_KEEPALIVE
void toki_clear_cache(void) {
    g_solver.reset();
    g_hash_mib = 0;
}

}  // extern "C"
