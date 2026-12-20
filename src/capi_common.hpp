#pragma once

#include "solver.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace toki_capi {
using namespace tsume;

inline constexpr char kInitialSfen[] =
    "lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL b - 1";

struct ParsedQuery {
    Board board;
    Side turn = Attack;
    std::vector<Board> prefix;
};

// Accepts:
//   "<rows> <color> <hand> <ply>"
//   "<rows> <color> <hand> <ply> moves <m1> <m2> ..."
//   "sfen <rows> <color> <hand> <ply> [moves ...]"
//   "position sfen <rows> <color> <hand> <ply> [moves ...]"
//   "startpos [moves ...]"
//   "position startpos [moves ...]"
inline ParsedQuery parse_query(std::string_view input) {
    std::istringstream in{std::string(input)};
    std::string first;
    if (!(in >> first)) throw std::invalid_argument("empty position");
    if (first == "position") {
        if (!(in >> first)) throw std::invalid_argument("empty position");
    }

    ParsedQuery out;
    if (first == "startpos") {
        out.board = Board::parse(kInitialSfen);
        out.turn = Attack;
    } else {
        std::string rows, color, hand, ply;
        if (first == "sfen") {
            if (!(in >> rows >> color >> hand >> ply))
                throw std::invalid_argument("invalid SFEN");
        } else {
            rows = first;
            if (!(in >> color >> hand >> ply))
                throw std::invalid_argument("invalid SFEN");
        }
        out.board = Board::parse(rows + " " + color + " " + hand + " " + ply);
        out.turn = (color == "b") ? Attack : Defend;
    }
    out.board.validate(out.turn, false);

    std::string token;
    if (in >> token) {
        if (token != "moves") throw std::invalid_argument("expected 'moves'");
        while (in >> token) {
            Move m = out.board.parse_move(out.turn, token);
            Board next = out.board;
            next.play(out.turn, m);
            if (out.turn == Attack ? next.checkers(Defend) != 0 : out.board.checkers(Defend) != 0) {
                if (out.prefix.size() >= MaxPly - 1)
                    throw std::invalid_argument("check history too long");
                out.prefix.push_back(out.board);
            } else {
                out.prefix.clear();
            }
            out.board = next;
            out.turn = other(out.turn);
        }
    }
    out.board.search_ply = 0;
    return out;
}

inline std::vector<std::string> split_whitespace(std::string_view s) {
    std::vector<std::string> out;
    std::istringstream in{std::string(s)};
    std::string tok;
    while (in >> tok) out.push_back(tok);
    return out;
}

inline std::string escape_json(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                    out += buf;
                } else {
                    out += static_cast<char>(ch);
                }
        }
    }
    return out;
}

inline const char* phase_name(Phase p) {
    switch (p) {
        case Phase::Solving: return "solving";
        case Phase::Optimizing: return "optimizing";
        case Phase::Historical: return "historical";
        case Phase::Verifying: return "verifying";
        case Phase::Finishing: return "finishing";
    }
    return "solving";
}

inline uint32_t phase_code(Phase p) {
    switch (p) {
        case Phase::Solving: return 0;
        case Phase::Optimizing: return 1;
        case Phase::Historical: return 2;
        case Phase::Verifying: return 3;
        case Phase::Finishing: return 4;
    }
    return 0;
}

inline const char* verdict_name(Verdict v) {
    switch (v) {
        case Verdict::Complete: return "complete";
        case Verdict::Incomplete: return "incomplete";
        case Verdict::Unknown: return "unknown";
    }
    return "unknown";
}

inline const char* finding_key(Finding f) {
    switch (f) {
        case Finding::Illegal: return "illegal";
        case Finding::Repetition: return "repetition";
        case Finding::NotTerminal: return "notTerminal";
        case Finding::NoMate: return "noMate";
        case Finding::Surplus: return "surplus";
        case Finding::FutileDrop: return "futileDrop";
        case Finding::LongerDefense: return "longerDefense";
        case Finding::Escape: return "escape";
        case Finding::BetterAttack: return "betterAttack";
        case Finding::Alternative: return "alternative";
        case Finding::LastMove: return "lastMove";
        case Finding::PromotionChoice: return "promotionChoice";
        case Finding::PlacementChoice: return "placementChoice";
        case Finding::Detour: return "detour";
        case Finding::Reordering: return "reordering";
        case Finding::DefenseChoice: return "defenseChoice";
        case Finding::FutileBoardBlock: return "futileBoardBlock";
        case Finding::ThematicPlacement: return "thematicPlacement";
        case Finding::MoveChoice: return "moveChoice";
        case Finding::LongerNonpromotion: return "longerNonpromotion";
        case Finding::Restoration: return "restoration";
        case Finding::TwoLonger: return "twoLonger";
        case Finding::OtherCapture: return "otherCapture";
    }
    return "unknown";
}

inline const char* finding_label_ja(Finding f) {
    switch (f) {
        case Finding::Alternative: return "余詰";
        case Finding::Surplus: return "駒余り";
        case Finding::PromotionChoice: return "成生非限定";
        case Finding::PlacementChoice: return "打場所非限定";
        case Finding::LastMove: return "最終手の駒余らずの別解";
        case Finding::DefenseChoice: return "変同";
        case Finding::ThematicPlacement: return "趣向作の打場所非限定";
        case Finding::Detour: return "迂回手順";
        case Finding::Reordering: return "手順前後";
        case Finding::MoveChoice: return "着手非限定";
        case Finding::LongerNonpromotion: return "嫌がらせ不成";
        case Finding::Restoration: return "復元型無駄合";
        case Finding::TwoLonger: return "２手変長";
        case Finding::OtherCapture: return "王手した駒と別の駒で取る無駄合";
        case Finding::FutileBoardBlock: return "移動合による無駄合";
        case Finding::FutileDrop: return "無駄合";
        case Finding::Repetition: return "連続王手の千日手";
        case Finding::Escape: return "逃れ";
        case Finding::LongerDefense: return "変化長手数";
        case Finding::BetterAttack: return "早詰";
        case Finding::NotTerminal: return "未収束";
        case Finding::Illegal: return "非合法手";
        case Finding::NoMate: return "不詰";
    }
    return "";
}

inline std::string japanese_move(Side side, Move m) {
    static constexpr const char* files[] = {"１","２","３","４","５","６","７","８","９"};
    static constexpr const char* ranks[] = {"一","二","三","四","五","六","七","八","九"};
    static constexpr const char* pieces[] = {
        "","歩","香","桂","銀","金","角","飛","玉",
        "と","成香","成桂","成銀","","馬","龍"
    };
    if (!m) return "";
    std::string s = side == Attack ? "▲" : "△";
    s += files[file(m.to())];
    s += ranks[rank(m.to())];
    s += pieces[m.before];
    if (m.is_drop()) s += side == Defend ? "合" : "打";
    else if (m.promotes()) s += "成";
    else if (promotable(m.before) && (table::zone[side] & (bit(m.from()) | bit(m.to())))) s += "不成";
    return s;
}

inline std::string describe_move(Side side, Move m) {
    return japanese_move(side, m) + "（" + m.usi() + "）";
}

inline std::string format_notice_ja(const Notice& n, Side first, std::span<const Move> line) {
    std::string s = finding_label_ja(n.kind);
    if (n.kind == Finding::OtherCapture) {
        s += n.ply > int(line.size()) ? "　詰上がりで " : "　" + std::to_string(n.ply) + "手目 ";
        if (!n.continuation.empty()) {
            return s + describe_move(Defend, n.move) + " " +
                   describe_move(Attack, n.continuation.front()) + "。趣向作のルールで許容";
        }
        return s + describe_move(Defend, n.move);
    }
    if (n.ply <= 0 || n.ply > int(line.size())) return s;
    Side turn = (n.ply % 2) ? first : other(first);
    s += "　" + std::to_string(n.ply) + "手目 ";
    if (n.kind == Finding::DefenseChoice) {
        s += describe_move(Defend, n.move);
        if (n.dual) {
            s += "　希望限定。この応手には" + std::to_string(n.dual_ply) + "手目 " +
                 describe_move(Attack, n.dual) + " の余詰あり";
        }
        return s;
    }
    s += describe_move(turn, line[n.ply - 1]);
    if (n.move && n.move != line[n.ply - 1]) s += " ／ " + describe_move(turn, n.move);
    if (n.kind == Finding::TwoLonger) {
        s += " 以下は残り" + std::to_string(n.length) + "手（全" +
             std::to_string(n.ply - 1 + n.length) + "手）で駒余り。歴史的ルールで許容";
    } else if (n.kind == Finding::Restoration) {
        s += " は歴史的ルールで無駄合";
    } else if (n.length > 0 && n.kind != Finding::LastMove) {
        s += " 以下" + std::to_string(n.length) + "手";
        if (n.surplus) s += *n.surplus ? "駒余り" : "駒余らず";
    }
    if (n.rejoin_to > 0) s += "。" + std::to_string(n.rejoin_to - 1) + "手目直後に合流";
    if (n.rejoin_paths > 1) s += "（最善" + std::to_string(n.rejoin_paths) + "通りを照合）";
    if (n.kind == Finding::ThematicPlacement || n.kind == Finding::MoveChoice ||
        n.kind == Finding::LongerNonpromotion || n.kind == Finding::Detour ||
        n.kind == Finding::Reordering) {
        s += "。趣向作のルールで許容";
    }
    return s;
}

inline void append_move_array(std::ostringstream& out, std::span<const Move> moves) {
    out << '[';
    for (std::size_t i = 0; i < moves.size(); ++i) {
        if (i) out << ',';
        out << '"' << escape_json(moves[i].usi()) << '"';
    }
    out << ']';
}

inline void append_notice_array(
    std::ostringstream& out,
    const std::vector<Notice>& notices,
    Side first,
    std::span<const Move> line
) {
    out << '[';
    for (std::size_t i = 0; i < notices.size(); ++i) {
        if (i) out << ',';
        const Notice& n = notices[i];
        out << "{\"kind\":\"" << finding_key(n.kind)
            << "\",\"label\":\"" << escape_json(finding_label_ja(n.kind))
            << "\",\"description\":\"" << escape_json(format_notice_ja(n, first, line))
            << "\",\"ply\":" << n.ply
            << ",\"move\":\"" << (n.move ? escape_json(n.move.usi()) : "")
            << "\",\"length\":" << n.length;
        if (n.surplus.has_value()) {
            out << ",\"surplus\":" << (*n.surplus ? "true" : "false");
        }
        out << ",\"continuation\":";
        append_move_array(out, n.continuation);
        if (n.rejoin_to > 0) out << ",\"rejoinTo\":" << n.rejoin_to;
        if (n.dual) {
            out << ",\"dualPly\":" << n.dual_ply
                << ",\"dual\":\"" << escape_json(n.dual.usi()) << '"';
        }
        out << '}';
    }
    out << ']';
}

inline std::string serialize_analysis_json(
    const char* status_str,
    const Analysis& a,
    Side first,
    uint64_t elapsed_ms,
    int error_code = 0,
    std::string_view error_message = {}
) {
    std::ostringstream out;
    out << "{\"status\":\"" << escape_json(status_str) << '"';
    if (!a.line.pv.empty()) {
        out << ",\"mateLength\":" << a.line.pv.size();
    } else if (a.line.length >= 0) {
        out << ",\"mateLength\":" << a.line.length;
    }
    out << ",\"moves\":";
    append_move_array(out, a.line.pv);
    out << ",\"surplus\":" << (a.line.surplus ? "true" : "false")
        << ",\"exact\":" << (a.exact ? "true" : "false")
        << ",\"limited\":" << (a.limited ? "true" : "false")
        << ",\"tiesChecked\":" << (a.ties_checked ? "true" : "false")
        << ",\"firstUnproved\":" << a.first_unproved
        << ",\"escape\":\"" << (a.escape ? escape_json(a.escape.usi()) : "") << '"'
        << ",\"verdict\":\"" << verdict_name(a.check.verdict) << '"'
        << ",\"findings\":";
    append_notice_array(out, a.check.findings, first, a.line.pv);
    out << ",\"accepted\":";
    append_notice_array(out, a.accepted, first, a.line.pv);
    out << ",\"finishes\":[";
    if (a.finishes.has_value()) {
        for (std::size_t i = 0; i < a.finishes->size(); ++i) {
            if (i) out << ',';
            const auto& f = (*a.finishes)[i];
            out << "{\"move\":\"" << escape_json(f.move.usi())
                << "\",\"surplus\":" << (f.surplus ? "true" : "false") << '}';
        }
    }
    out << "],\"nodes\":" << a.stats.nodes
        << ",\"elapsedMs\":" << elapsed_ms;
    if (!a.stopped.empty()) {
        out << ",\"stopped\":\"" << escape_json(a.stopped) << '"';
    }
    if (error_code != 0 || !error_message.empty()) {
        out << ",\"error\":{\"code\":" << error_code
            << ",\"message\":\"" << escape_json(error_message) << "\"}";
    }
    out << '}';
    return out.str();
}

inline std::string serialize_error_json(
    const char* status_str,
    int error_code,
    std::string_view error_message,
    uint64_t elapsed_ms = 0
) {
    Analysis empty;
    return serialize_analysis_json(status_str, empty, Attack, elapsed_ms, error_code, error_message);
}

inline Analysis run_with_exclusions(
    Solver& solver,
    const ParsedQuery& q,
    const std::vector<std::string>& excluded_usi,
    const Options& opt,
    Limits limits,
    const Reporter& reporter
) {
    if (excluded_usi.empty() || q.turn != Attack) {
        return solver.run(q.board, q.turn, q.prefix, opt, limits, reporter);
    }

    q.board.validate(Attack);
    MoveList legal;
    q.board.generate(Attack, legal);
    std::vector<Move> candidates;
    candidates.reserve(legal.size);
    for (Move m : legal) {
        const std::string u = m.usi();
        if (std::find(excluded_usi.begin(), excluded_usi.end(), u) == excluded_usi.end()) {
            candidates.push_back(m);
        }
    }

    if (candidates.empty()) {
        Analysis out;
        out.status = Status::NoMate;
        return out;
    }

    std::vector<Board> sub_prefix = q.prefix;
    if (sub_prefix.size() < MaxPly - 1) sub_prefix.push_back(q.board);

    const auto start = std::chrono::steady_clock::now();
    std::uint64_t total_nodes = 0;
    for (Move m : candidates) {
        if (limits.stop && limits.stop->load(std::memory_order_relaxed)) {
            Analysis out;
            out.status = Status::Unknown;
            out.stats.nodes = total_nodes;
            out.stopped = "cancelled";
            return out;
        }
        Limits sub_limits = limits;
        if (limits.millis > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
            const auto rem = limits.millis - elapsed;
            if (rem <= 0) {
                Analysis out;
                out.status = Status::Unknown;
                out.stats.nodes = total_nodes;
                out.stopped = "time";
                return out;
            }
            sub_limits.millis = rem;
        }
        Board next = q.board;
        next.play(Attack, m);
        next.search_ply = 0;

        Analysis sub = solver.run(next, Defend, sub_prefix, opt, sub_limits, reporter);
        total_nodes += sub.stats.nodes;
        if (sub.status == Status::Mate) {
            sub.line.pv.insert(sub.line.pv.begin(), m);
            if (sub.line.length >= 0) sub.line.length += 1;
            sub.stats.nodes = total_nodes;
            return sub;
        }
        if (sub.status == Status::Unknown) {
            sub.stats.nodes = total_nodes;
            return sub;
        }
    }

    Analysis out;
    out.status = Status::NoMate;
    out.stats.nodes = total_nodes;
    return out;
}

}  // namespace toki_capi
