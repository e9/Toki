#ifndef TOKI_H
#define TOKI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t memory_mb;       /* Hash budget in MiB (16..2048, default 64). */
    uint32_t time_limit_ms;   /* Wall-clock limit in ms (0 = unlimited). */
    uint32_t optimal_limit;   /* OPTIMAL_LIMIT (1..4095, default 17). */
    uint8_t optimal;          /* OPTIMAL_MODE (0 or 1, default 1). */
    uint8_t complete;         /* COMPLETE_MODE (0 or 1, default 0). */
    uint8_t thematic;         /* THEMATIC_MODE (0 or 1, default 0). */
    uint8_t historical;       /* HISTORICAL_MODE (0 or 1, default 0). */
} toki_options_t;

/* Runs Toki analysis on a SFEN or "sfen ... moves ..." / "startpos moves ..." query.
   Returns a heap-allocated UTF-8 JSON string containing:
     status, moves, mateLength, surplus, exact, limited, tiesChecked, firstUnproved,
     escape, verdict, findings, accepted, finishes, nodes, elapsedMs, stopped, error.
   Caller must free the returned pointer with toki_free_string(). */
char *toki_analyze_json(const char *query, const toki_options_t *options);

/* Same as toki_analyze_json, excluding one or more space-separated USI root moves. */
char *toki_analyze_excluding_json(
    const char *query,
    const char *excluded_root_moves,
    const toki_options_t *options
);

void toki_free_string(char *str);
void toki_cancel(void);
void toki_clear_cache(void);
void toki_shutdown(void);
const char *toki_version(void);

uint64_t toki_progress_nodes(void);
uint64_t toki_progress_elapsed_ms(void);
uint32_t toki_progress_best_mate_length(void);
/* 0=solving, 1=optimizing, 2=historical, 3=verifying, 4=finishing */
uint32_t toki_progress_phase(void);
void toki_progress_pv(char *buf, uint32_t buf_size);

#ifdef __cplusplus
}
#endif

#endif
