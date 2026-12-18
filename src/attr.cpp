// -*- coding: utf-8 -*-
// R5 核心：命名属性注册表 + CSS 风格选择器 + 属性 span 表 + 列级脏区 diff。
// 与行级 diff 并存可切换；不做完整 Cell 网格（无状态列切分 + run/列簇归并）。
#include "vapor/attr_ext.hpp"
#include "vapor/util.hpp"
#include "vapor/json_ir.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace vapor {
namespace ext { void set_error(const std::string&); }

namespace attr {
namespace {

std::mutex g_mutex;

// ---- 内建属性位表（与 sgr.cpp::flag_codes 一一对应） ----------------------
struct Builtin { const char* name; vapor_attr_bits_t bit; const char* on, *off; };
static const Builtin kBuiltins[] = {
    {"bold",              VAPOR_ATTR_BOLD,              "1",    "22"},
    {"dim",               VAPOR_ATTR_DIM,               "2",    "22"},
    {"faint",             VAPOR_ATTR_DIM,               "2",    "22"},
    {"italic",            VAPOR_ATTR_ITALIC,            "3",    "23"},
    {"underline",         VAPOR_ATTR_UNDERLINE,         "4",    "24"},
    {"blink",             VAPOR_ATTR_BLINK,             "5",    "25"},
    {"reverse",           VAPOR_ATTR_REVERSE,           "7",    "27"},
    {"hidden",            VAPOR_ATTR_HIDDEN,            "8",    "28"},
    {"strike",            VAPOR_ATTR_STRIKE,             "9",    "29"},
    {"highlight",         VAPOR_ATTR_HIGHLIGHT,         "1;7",  "22;27"},
    {"double_underline",  VAPOR_ATTR_DOUBLE_UNDERLINE,  "21",   "24"},
    {"overline",          VAPOR_ATTR_OVERLINE,          "53",   "55"},
    {"fraktur",           VAPOR_ATTR_FRAKTUR,           "20",   "23"},
    {"blink_fast",        0,                            "6",    "25"},   // 见下方重映射
};

std::map<std::string, AttrDef> g_attrs;
uint64_t g_next_attr_id = 1;
// span 表：g_live_spans = 宿主持久声明；g_spans = live + 本帧组件声明的合并视图
std::map<uint64_t, Span> g_spans;
std::map<uint64_t, Span> g_live_spans;
uint64_t g_next_span_id = 1;
// 本帧声明（组件/宿主每帧重声明）
std::map<uint64_t, Span> g_frame_declared;
int32_t g_mode = VAPOR_DIFF_LINE;
vapor_col_stats_t g_stats{};
uint64_t g_frame_seq = 0;

void err(const std::string& m) { ext::set_error(m); }

void init_builtins() {
    if (!g_attrs.empty()) return;
    // 主表（12 个独立位）+ 别名
    for (int i = 0; i < 13; ++i) {
        const Builtin& b = kBuiltins[i];
        if (std::string(b.name) == "blink_fast") continue;
        g_attrs[b.name] = AttrDef{b.name, b.on, b.off, "builtin", b.bit, 0, 0};
    }
    // blink_fast 复用 blink 的关码但独立位（1<<18 之上的自定义位由注册器分配）；
    // 这里显式挂到自定义区第 0 位并标记 builtin 别名，避免与内建位冲突。
    g_attrs["blink_fast"] = AttrDef{"blink_fast", "6", "25", "builtin",
                                     (vapor_attr_bits_t)VAPOR_ATTR_CUSTOM_FIRST, 0, 0};
    g_next_attr_id = 1;
}

std::string sgr_params(vapor_attr_bits_t bits, bool on) {
    std::string params;
    std::set<vapor_attr_bits_t> seen;   // dim/faint 等别名共用一位，只输出一次
    for (auto& kv : g_attrs) {
        const AttrDef& d = kv.second;
        if (!(bits & d.bit) || seen.count(d.bit)) continue;
        seen.insert(d.bit);
        const char* p = on ? d.on_params.c_str() : d.off_params.c_str();
        if (!*p) continue;
        if (!params.empty()) params += ";";
        params += p;
    }
    if (params.empty()) return "";
    return "\033[" + params + "m";
}

}  // namespace (匿名：内部状态与 sgr_params / init_builtins)

vapor_status_t register_def(const vapor_attr_def_t* d, vapor_attr_bits_t* out_bit) {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins();
    if (!d || !d->name || !*d->name) return VAPOR_ERR_INVALID_ARG;
    if (d->alias_of && *d->alias_of) {
        auto it = g_attrs.find(d->alias_of);
        if (it == g_attrs.end()) return VAPOR_ERR_NOT_FOUND;
        g_attrs[d->name] = AttrDef{d->name,
            d->on_params ? d->on_params : it->second.on_params,
            d->off_params ? d->off_params : it->second.off_params,
            d->doc ? d->doc : "", it->second.bit, 0, 0};
        if (out_bit) *out_bit = it->second.bit;
        return VAPOR_OK;
    }
    if (g_attrs.count(d->name)) return VAPOR_ERR_ALREADY_EXISTS;
    // 从 CUSTOM_FIRST 起找第一个空位
    vapor_attr_bits_t bit = 0;
    for (unsigned i = 12; i < 31; ++i) {
        vapor_attr_bits_t b = (vapor_attr_bits_t)(1u << i);
        bool used = false;
        for (auto& kv : g_attrs) if (kv.second.bit == b) { used = true; break; }
        if (!used) { bit = b; break; }
    }
    if (!bit) return VAPOR_ERR_INTERNAL;
    uint64_t id = g_next_attr_id++;
    g_attrs[d->name] = AttrDef{d->name,
        d->on_params ? d->on_params : "", d->off_params ? d->off_params : "",
        d->doc ? d->doc : "", bit, id, id + 1};
    if (out_bit) *out_bit = bit;
    return VAPOR_OK;
}
vapor_status_t unregister_name(const char* name) {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins();
    if (!name) return VAPOR_ERR_INVALID_ARG;
    auto it = g_attrs.find(name);
    if (it == g_attrs.end()) return VAPOR_ERR_NOT_FOUND;
    if (!it->second.owner_begin) return VAPOR_ERR_UNSUPPORTED;  // 内建不可删
    g_attrs.erase(it);
    return VAPOR_OK;
}
size_t attr_count() {
    std::lock_guard<std::mutex> lk(g_mutex); init_builtins(); return g_attrs.size();
}
std::string name_at(size_t i) {
    std::lock_guard<std::mutex> lk(g_mutex); init_builtins();
    size_t k = 0;
    for (auto& kv : g_attrs) if (k++ == i) return kv.first;
    return "";
}
std::string info_json(const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mutex); init_builtins();
    auto it = g_attrs.find(name);
    if (it == g_attrs.end()) return "";
    const AttrDef& d = it->second;
    Value v = Value::dict({{"name", Value(d.name)}, {"bit", Value((long long)d.bit)},
        {"on", Value(d.on_params)}, {"off", Value(d.off_params)}, {"doc", Value(d.doc)}});
    return json_dumps(v);
}

uint32_t caps_bits() {
    return VAPOR_ABI_CAP_ATTRS | VAPOR_ABI_CAP_SELECTOR | VAPOR_ABI_CAP_COL_DIFF;
}

vapor_attr_bits_t bit_of(const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins();
    auto it = g_attrs.find(name);
    return it == g_attrs.end() ? 0 : it->second.bit;
}
std::string apply_bits(vapor_attr_bits_t bits) {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins(); return sgr_params(bits, true);
}
std::string off_bits(vapor_attr_bits_t bits) {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins(); return sgr_params(bits, false);
}
Value attrs_json() {
    std::lock_guard<std::mutex> lk(g_mutex);
    init_builtins();
    VList l;
    for (auto& kv : g_attrs) {
        const AttrDef& d = kv.second;
        l.push_back(Value::dict({{"name", Value(d.name)},
            {"bit", Value((long long)d.bit)},
            {"on", Value(d.on_params)}, {"off", Value(d.off_params)},
            {"doc", Value(d.doc)}}));
    }
    return Value::list(std::move(l));
}

// ---- span 表 ---------------------------------------------------------------
void tag_current_span(uint64_t id, const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_frame_declared.find(id);
    if (it != g_frame_declared.end()) it->second.tag = tag;
}
void place_span(const Span& s) {
    std::lock_guard<std::mutex> lk(g_mutex);
    uint64_t id = g_next_span_id++;
    g_frame_declared[id] = s;
}
void place_live(const vapor_attr_span_t& d) {
    Span s;
    s.row = std::max(1, d.row);
    s.col = std::max(1, d.col);
    s.w = std::max(1, d.w);
    s.bits = d.bits;
    s.tag = d.tag[0] ? d.tag : "";
    s.owner_begin = d.owner_begin; s.owner_end = d.owner_end;
    s.epoch = d.epoch;
    std::lock_guard<std::mutex> lk(g_mutex);
    uint64_t id = g_next_span_id++;
    g_live_spans[id] = s;
    g_spans[id] = s;
}
void place(const vapor_attr_span_t& d) {
    Span s;
    s.row = std::max(1, d.row);
    s.col = std::max(1, d.col);
    s.w = std::max(1, d.w);
    s.bits = d.bits;
    s.tag = d.tag[0] ? d.tag : "";
    s.owner_begin = d.owner_begin; s.owner_end = d.owner_end;
    s.epoch = d.epoch;
    place_span(s);
}
size_t span_count() {
    std::lock_guard<std::mutex> lk(g_mutex); return g_spans.size();
}
Value spans_json() {
    std::map<uint64_t, Span> live;
    { std::lock_guard<std::mutex> lk(g_mutex); live = g_spans; }
    VList l;
    for (auto& kv : live) {
        const Span& s = kv.second;
        l.push_back(Value::dict({{"id", Value((long long)kv.first)},
            {"row", Value((long long)s.row)}, {"col", Value((long long)s.col)},
            {"w", Value((long long)s.w)}, {"bits", Value((long long)s.bits)},
            {"tag", Value(s.tag)}, {"epoch", Value((long long)s.epoch)}}));
    }
    return Value::list(std::move(l));
}
Value select_json(const vapor_attr_selector_t& sel) {
    std::map<uint64_t, Span> live;
    { std::lock_guard<std::mutex> lk(g_mutex); live = g_spans; }
    auto in_range = [](int v, int lo, int hi) { return lo < 0 || (v >= lo && (hi < 0 || v <= hi)); };
    VList l;
    for (auto& kv : live) {
        const Span& s = kv.second;
        std::vector<bool> conds;
        conds.push_back((s.bits & sel.require) == sel.require);
        conds.push_back((s.bits & sel.forbid) == 0);
        conds.push_back(in_range(s.row, sel.row_min, sel.row_max));
        conds.push_back(in_range(s.col, sel.col_min, sel.col_max));
        conds.push_back(sel.tag[0] == 0 || sel.tag == s.tag);
        bool ok = sel.match_mode == 1
            ? std::any_of(conds.begin(), conds.end(), [](bool b){ return b; })
            : std::all_of(conds.begin(), conds.end(), [](bool b){ return b; });
        if (!ok) continue;
        l.push_back(Value::dict({{"id", Value((long long)kv.first)},
            {"row", Value((long long)s.row)}, {"col", Value((long long)s.col)},
            {"w", Value((long long)s.w)}, {"bits", Value((long long)s.bits)},
            {"tag", Value(s.tag)}}));
    }
    return Value::list(std::move(l));
}

// ---- 选择器编译 ------------------------------------------------------------
void selector_compile(const char* spec, vapor_attr_selector_t* out) {
    std::memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out); out->abi_version = VAPOR_ABI_VERSION;
    out->row_min = out->row_max = out->col_min = out->col_max = -1;
    if (!spec || !*spec) return;
    std::string s(spec);
    // 合取项：空白或逗号分隔
    std::vector<std::string> toks;
    std::string cur;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == ',') { if (!cur.empty()) toks.push_back(cur), cur.clear(); }
        else {
            cur += c;
            // CSS 连写：[bold][!dim] 在 ']' 处切块
            if (c == ']' && !cur.empty() && cur[0] == '[') { toks.push_back(cur); cur.clear(); }
        }
    }
    if (!cur.empty()) toks.push_back(cur);
    for (auto& t : toks) {
        if (t == "*") continue;
        if (t.size() >= 3 && t[0] == '[' && t.back() == ']') {
            std::string body = t.substr(1, t.size() - 2);
            bool neg = !body.empty() && body[0] == '!';
            if (neg) body.erase(0, 1);
            vapor_attr_bits_t b = bit_of(body);
            if (!b) { err("selector: unknown attribute '" + body + "'"); continue; }
            if (neg) out->forbid |= b; else out->require |= b;
            continue;
        }
        if (t[0] == '#') {
            std::snprintf(out->tag, sizeof(out->tag), "%s", t.c_str() + 1);
            continue;
        }
        if (t[0] == '@') {
            std::string a = t.substr(1);
            size_t colon = a.find(':');
            std::string rs = colon == std::string::npos ? a : a.substr(0, colon);
            std::string cs = colon == std::string::npos ? "" : a.substr(colon + 1);
            auto rng = [](const std::string& x, int& lo, int& hi) {
                if (x.empty()) return;
                size_t d = x.find('-', x[0] == '-' ? 1 : 0);
                if (d == std::string::npos) { lo = hi = std::atoi(x.c_str()); }
                else { lo = std::atoi(x.substr(0, d).c_str()); hi = std::atoi(x.substr(d + 1).c_str()); }
            };
            rng(rs, out->row_min, out->row_max);
            rng(cs, out->col_min, out->col_max);
            continue;
        }
        err("selector: ignoring token '" + t + "'");
    }
}

// ---- 列级脏区 diff ---------------------------------------------------------
namespace {

struct Cell { int col = 1; std::string bytes; };  // SGR 前缀 + UTF-8 glyph

// 无状态列切分：按显示列对齐，跳过 CSI/OSC 但附着到下一个 glyph
std::vector<Cell> cells_of(const std::string& line) {
    std::vector<Cell> out;
    int col = 1;
    size_t i = 0;
    std::string pending;
    while (i < line.size()) {
        unsigned char c = (unsigned char)line[i];
        if (c == 0x1b) {
            size_t j = i + 1;
            if (j < line.size() && line[j] == '[') {
                ++j;
                while (j < line.size() && !((unsigned char)line[j] >= 0x40 && (unsigned char)line[j] <= 0x7e)) ++j;
                if (j < line.size()) ++j;
            } else if (j < line.size() && line[j] == ']') {
                ++j;
                while (j < line.size()) {
                    if ((unsigned char)line[j] == 0x07) { ++j; break; }
                    if (line[j] == 0x1b && j + 1 < line.size() && line[j + 1] == '\\') { j += 2; break; }
                    ++j;
                }
            } else ++j;
            if (j <= i) j = i + 1;
            pending += line.substr(i, j - i);
            i = j;
            continue;
        }
        size_t n = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        if (i + n > line.size()) n = 1;
        std::string g = line.substr(i, n);
        auto cps = utf8_codepoints(g);
        int w = cps.empty() ? 1 : cp_width(cps[0]);
        if (w < 0) w = 0;
        out.push_back(Cell{col, pending + g});
        pending.clear();
        col += w;   // 组合字符 0 不推进，CJK 2 推进两列
        i += n;
    }
    return out;
}

struct Run { int row = 1, col0 = 1, col1 = 1; std::string payload; };

// 找某行某列的属性 bits（span 命中：row 相等且列落在 [col, col+w)）
vapor_attr_bits_t bits_at(int row, int col) {
    std::lock_guard<std::mutex> lk(g_mutex);
    vapor_attr_bits_t b = 0;
    for (auto& kv : g_spans) {
        const Span& s = kv.second;
        if (s.row == row && col >= s.col && col < s.col + s.w) b |= s.bits;
    }
    return b;
}

}  // namespace

// 单行的脏区 run 集合（供纯列级与混合模式共用）
struct RowRuns {
    int row = 1;
    std::vector<Run> runs;
    int changed_cells = 0;
    size_t bytes = 0;          // 该行走列级定位的产物字节数
};
RowRuns row_runs(int row, const std::string& x, const std::string& y) {
    RowRuns rr;
    rr.row = row;
    auto a = cells_of(x), b = cells_of(y);
    std::map<int, std::string> ax, bx;
    for (auto& c : a) ax[c.col] = c.bytes;
    for (auto& c : b) bx[c.col] = c.bytes;
    std::set<int> cols;
    for (auto& kv : ax) cols.insert(kv.first);
    for (auto& kv : bx) cols.insert(kv.first);
    std::vector<int> diffcols;
    for (int c : cols) {
        std::string av = ax.count(c) ? ax[c] : std::string();
        std::string bv = bx.count(c) ? bx[c] : std::string();
        if (av != bv) diffcols.push_back(c);
    }
    rr.changed_cells = (int)diffcols.size();
    for (size_t i = 0; i < diffcols.size();) {
        int c0 = diffcols[i], c1 = c0;
        size_t j = i + 1;
        while (j < diffcols.size() && diffcols[j] == c1 + 1) { c1 = diffcols[j]; ++j; }
        Run run;
        run.row = row; run.col0 = c0; run.col1 = c1;
        for (int c = c0; c <= c1; ++c) run.payload += (bx.count(c) ? bx[c] : " ");
        rr.runs.push_back(std::move(run));
        i = j;
    }
    // 新行更短：擦掉尾部残留
    if (!b.empty() && !a.empty()) {
        int amax = a.back().col, bmax = b.back().col;
        if (bmax < amax) {
            if (rr.runs.empty()) {
                Run run; run.row = row; run.col0 = bmax; run.col1 = bmax;
                run.payload = "\033[K"; rr.runs.push_back(std::move(run));
            } else rr.runs.back().payload += "\033[K";
        }
    }
    for (auto& run : rr.runs) {
        vapor_attr_bits_t bits = bits_at(run.row, run.col0);
        std::string on = apply_bits(bits), off = off_bits(bits);
        rr.bytes += ("\033[" + std::to_string(run.row) + ";" +
                     std::to_string(run.col0) + "H").size() + on.size() +
                    run.payload.size() + off.size();
    }
    return rr;
}
// 单行走行级重画的产物（与 merge_window 同形：CSI r;1H + 行 + CSI K）
std::string line_redraw(int row, const std::string& y) {
    return "\033[" + std::to_string(row) + ";1H" + y + "\033[K";
}

// 结构化 diff 结果：底层只算不写全局 stats，避免多次计算互相覆盖
struct DiffResult {
    std::string bytes;
    int changed_lines = 0, changed_cells = 0, runs = 0, columns = 0;
    int line_rows = 0, column_rows = 0;
    size_t line_cost = 0;        // 全行级重画成本
    size_t hybrid_saved = 0;     // 混合相对全行级省下的字节
};

DiffResult column_result(const std::string& prev, const std::string& next) {
    auto A = split_lines(prev), B = split_lines(next);
    size_t n = std::max(A.size(), B.size());
    DiffResult R;
    std::vector<Run> runs;
    for (size_t r = 0; r < n; ++r) {
        std::string x = r < A.size() ? A[r] : std::string();
        std::string y = r < B.size() ? B[r] : std::string();
        if (x == y) continue;
        ++R.changed_lines;
        RowRuns rr = row_runs((int)r + 1, x, y);
        R.changed_cells += rr.changed_cells;
        R.line_cost += line_redraw((int)r + 1, y).size();
        for (auto& run : rr.runs) runs.push_back(run);
    }
    // 跨行同列归并成「列簇」：三行各改一个字符 → 行级要三行，列级只发一列簇的若干定位
    std::map<int, std::vector<Run>> by_col;
    for (auto& run : runs) by_col[run.col0].push_back(run);
    R.runs = (int)runs.size();
    R.columns = (int)by_col.size();
    for (auto& kv : by_col) {
        auto& v = kv.second;
        std::sort(v.begin(), v.end(), [](const Run& p, const Run& q){ return p.row < q.row; });
        for (auto& run : v) {
            R.bytes += "\033[" + std::to_string(run.row) + ";" + std::to_string(run.col0) + "H";
            vapor_attr_bits_t bits = bits_at(run.row, run.col0);
            R.bytes += apply_bits(bits) + run.payload + off_bits(bits);
        }
    }
    return R;
}

// ---- 混合 diff：逐行各取所长，合并成一份产物 ------------------------------
DiffResult hybrid_result(const std::string& prev, const std::string& next) {
    auto A = split_lines(prev), B = split_lines(next);
    size_t n = std::max(A.size(), B.size());
    DiffResult R;
    std::set<int> col_clusters;
    for (size_t r = 0; r < n; ++r) {
        std::string x = r < A.size() ? A[r] : std::string();
        std::string y = r < B.size() ? B[r] : std::string();
        if (x == y) continue;
        ++R.changed_lines;
        int row = (int)r + 1;
        RowRuns rr = row_runs(row, x, y);
        R.changed_cells += rr.changed_cells;
        R.runs += (int)rr.runs.size();
        size_t lc = line_redraw(row, y).size();
        R.line_cost += lc;
        // 逐行决策：列级定位比整行重画更省才走列级，否则整行重画
        if (!rr.runs.empty() && rr.bytes < lc) {
            ++R.column_rows;
            for (auto& run : rr.runs) {
                col_clusters.insert(run.col0);
                R.bytes += "\033[" + std::to_string(run.row) + ";" +
                           std::to_string(run.col0) + "H";
                vapor_attr_bits_t bits = bits_at(run.row, run.col0);
                R.bytes += apply_bits(bits) + run.payload + off_bits(bits);
            }
        } else {
            ++R.line_rows;
            R.bytes += line_redraw(row, y);
        }
    }
    R.columns = (int)col_clusters.size();
    R.hybrid_saved = R.line_cost > R.bytes.size() ? R.line_cost - R.bytes.size() : 0;
    return R;
}

void record_stats(const DiffResult& R, int mode, size_t column_cost) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_stats.changed_lines = R.changed_lines;
    g_stats.changed_cells = R.changed_cells;
    g_stats.runs = R.runs;
    g_stats.columns = R.columns;
    g_stats.line_bytes = R.line_cost;
    g_stats.column_bytes = column_cost;
    g_stats.mode = mode;
    g_stats.hybrid_bytes = R.bytes.size();
    g_stats.line_rows = R.line_rows;
    g_stats.column_rows = R.column_rows;
    g_stats.hybrid_saved = (int)R.hybrid_saved;
}

std::string column_bytes(const std::string& prev, const std::string& next) {
    DiffResult R = column_result(prev, next);
    record_stats(R, VAPOR_DIFF_COLUMN, R.bytes.size());
    return R.bytes;
}
std::string hybrid_bytes(const std::string& prev, const std::string& next) {
    DiffResult R = hybrid_result(prev, next);
    DiffResult C = column_result(prev, next);     // 纯列级成本，供对比
    record_stats(R, VAPOR_DIFF_HYBRID, C.bytes.size());
    return R.bytes;
}

void stats(vapor_col_stats_t* out) {
    std::lock_guard<std::mutex> lk(g_mutex);
    size_t cap = out->struct_size ? out->struct_size : sizeof(*out);
    if (cap > sizeof(*out)) cap = sizeof(*out);
    std::memset(out, 0, cap);
    out->struct_size = sizeof(*out); out->abi_version = VAPOR_ABI_VERSION;
    out->changed_lines = g_stats.changed_lines;
    out->changed_cells = g_stats.changed_cells;
    out->runs = g_stats.runs;
    out->columns = g_stats.columns;
    out->line_bytes = g_stats.line_bytes;
    out->column_bytes = g_stats.column_bytes;
    out->mode = g_stats.mode;
    if (cap >= VAPOR_COL_STATS_SIZE_HYBRID) {
        out->hybrid_bytes = g_stats.hybrid_bytes;
        out->line_rows = g_stats.line_rows;
        out->column_rows = g_stats.column_rows;
        out->hybrid_saved = g_stats.hybrid_saved;
    }
}
int32_t diff_mode() { std::lock_guard<std::mutex> lk(g_mutex); return g_mode; }
void set_diff_mode(int32_t m) { std::lock_guard<std::mutex> lk(g_mutex); g_mode = m; }
vapor_attr_bits_t bits_of_tag(const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    vapor_attr_bits_t b = 0;
    for (auto& kv : g_spans) if (kv.second.tag == tag) b |= kv.second.bits;
    for (auto& kv : g_frame_declared) if (kv.second.tag == tag) b |= kv.second.bits;
    return b;
}
void frame_diff_begin(uint64_t render_seq) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_seq = render_seq;
    g_frame_declared.clear();
}

std::string frame_diff(const std::string& prev, const std::string& next) {
    // 结算本帧声明的 span（与 graphic intent 同构：每帧重声明，未声明者淘汰）
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_spans = g_live_spans;               // 宿主持久 span 跨帧存活
        for (auto& kv : g_frame_declared) g_spans[kv.first] = kv.second;
        g_frame_declared.clear();
    }
    std::string line = merge_window(prev, next);
    int32_t mode;
    { std::lock_guard<std::mutex> lk(g_mutex); mode = g_mode; }
    int used = VAPOR_DIFF_LINE;
    std::string out = line;
    if (mode == VAPOR_DIFF_COLUMN) {
        DiffResult R = column_result(prev, next);
        used = VAPOR_DIFF_COLUMN; out = R.bytes;
        record_stats(R, used, R.bytes.size());
    } else if (mode == VAPOR_DIFF_HYBRID) {
        DiffResult R = hybrid_result(prev, next);
        DiffResult C = column_result(prev, next);
        used = VAPOR_DIFF_HYBRID; out = R.bytes;
        record_stats(R, used, C.bytes.size());
    } else if (mode == VAPOR_DIFF_AUTO) {
        DiffResult C = column_result(prev, next);
        if (C.bytes.size() < line.size()) { used = VAPOR_DIFF_COLUMN; out = C.bytes; }
        else used = VAPOR_DIFF_LINE;
        DiffResult R = hybrid_result(prev, next);
        record_stats(R, used, C.bytes.size());
        {   // AUTO 与 HYBRID 无关：mode 字段记实际采用者，line_bytes 记行级产物
            std::lock_guard<std::mutex> lk(g_mutex);
            g_stats.line_bytes = line.size();
            g_stats.hybrid_bytes = R.bytes.size();
            g_stats.line_rows = R.line_rows;
            g_stats.column_rows = R.column_rows;
            g_stats.hybrid_saved = R.hybrid_saved;
        }
    } else {
        // 默认 LINE：旧路径零变化，但仍填一份诊断
        DiffResult R = hybrid_result(prev, next);
        DiffResult C = column_result(prev, next);
        record_stats(R, VAPOR_DIFF_LINE, C.bytes.size());
        { std::lock_guard<std::mutex> lk(g_mutex); g_stats.line_bytes = line.size(); }
    }
    return out;
}

// ---- 生命周期结算 ----------------------------------------------------------
uint64_t checkpoint() { std::lock_guard<std::mutex> lk(g_mutex); return g_next_span_id; }
void rollback_owner(uint64_t begin, uint64_t end) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto it = g_attrs.begin(); it != g_attrs.end();)
        if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_attrs.erase(it);
        else ++it;
    for (auto it = g_live_spans.begin(); it != g_live_spans.end();)
        if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_live_spans.erase(it);
        else ++it;
    for (auto it = g_spans.begin(); it != g_spans.end();)
        if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_spans.erase(it);
        else ++it;
    for (auto it = g_frame_declared.begin(); it != g_frame_declared.end();)
        if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_frame_declared.erase(it);
        else ++it;
}
void rollback_tag(const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto it = g_live_spans.begin(); it != g_live_spans.end();)
        if (it->second.tag == tag) it = g_live_spans.erase(it);
        else ++it;
    for (auto it = g_spans.begin(); it != g_spans.end();)
        if (it->second.tag == tag) it = g_spans.erase(it);
        else ++it;
}
void rollback_app() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_declared.clear();
}
void clear_spans() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_spans.clear(); g_live_spans.clear(); g_frame_declared.clear();
}
void dispose_all() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_spans.clear(); g_live_spans.clear(); g_frame_declared.clear();
    for (auto it = g_attrs.begin(); it != g_attrs.end();)
        if (it->second.owner_begin) it = g_attrs.erase(it);   // 只清插件自定义，内建保留
        else ++it;
}

}  // namespace attr
}  // namespace vapor
