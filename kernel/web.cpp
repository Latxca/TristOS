// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "web.hpp"
#include "certs.hpp"
#include "drivers/fb_console.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "tls.hpp"

namespace trist::web {
namespace {

void copy_text(char* destination, const char* source, size_t capacity) {
    if (!destination || capacity == 0) return;
    size_t i = 0;
    if (source) {
        while (i + 1 < capacity && source[i] != 0) {
            destination[i] = source[i];
            ++i;
        }
    }
    destination[i] = 0;
}

void append_text(char* dst, size_t cap, const char* src) {
    if (!dst || !src || cap == 0) return;
    size_t pos = 0;
    while (pos < cap && dst[pos] != '\0') ++pos;
    for (size_t i = 0; src[i] != '\0' && pos + 1 < cap; ++i) dst[pos++] = src[i];
    if (pos < cap) dst[pos] = '\0';
}

bool begins(const char* text, const char* prefix) {
    if (!text || !prefix) return false;
    while (*prefix != 0 && *text == *prefix) { ++text; ++prefix; }
    return *prefix == 0;
}

char to_lower_c(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower_c(a[i]) != to_lower_c(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

// ---------- CSS Parser ----------

struct CssRule {
    bool used;
    char selector[24];
    uint32_t color_rgb;
    uint32_t bg_rgb;
    bool has_color;
    bool has_bg;
    bool hidden;
    int32_t pad_px;
};

uint32_t parse_css_color(const char* val, bool* ok) {
    if (ok) *ok = false;
    if (!val) return 0xFFFFFFu;
    while (*val == ' ' || *val == '\t') ++val;
    if (val[0] == '#') {
        uint32_t c = 0;
        int d = 0;
        for (int i = 1; i <= 6 && val[i] != '\0'; ++i) {
            const char ch = val[i];
            uint32_t v = 0;
            if (ch >= '0' && ch <= '9') v = ch - '0';
            else if (ch >= 'a' && ch <= 'f') v = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') v = ch - 'A' + 10;
            else break;
            c = (c << 4) | v;
            ++d;
        }
        if (d == 6) {
            if (ok) *ok = true;
            return c;
        }
    }
    if (ok) *ok = true;
    if (eq_ci(val, "white")) return 0xFFFFFFu;
    if (eq_ci(val, "black")) return 0x101418u;
    if (eq_ci(val, "red")) return 0xE84848u;
    if (eq_ci(val, "green")) return 0x38C868u;
    if (eq_ci(val, "blue")) return 0x3890F0u;
    if (eq_ci(val, "yellow")) return 0xF5D048u;
    if (eq_ci(val, "cyan")) return 0x30D0E8u;
    if (eq_ci(val, "gray") || eq_ci(val, "grey")) return 0x8A94A0u;
    if (eq_ci(val, "navy")) return 0x102848u;
    if (ok) *ok = false;
    return 0xFFFFFFu;
}

void parse_css_declarations(const char* decls, size_t len, CssRule& rule) {
    size_t i = 0;
    while (i < len) {
        while (i < len && (decls[i] == ' ' || decls[i] == '\t' || decls[i] == '\r' || decls[i] == '\n' || decls[i] == ';')) ++i;
        char prop[32]{};
        size_t pi = 0;
        while (i < len && decls[i] != ':' && decls[i] != ';') {
            if (pi + 1 < sizeof(prop) && decls[i] != ' ' && decls[i] != '\t') prop[pi++] = to_lower_c(decls[i]);
            ++i;
        }
        prop[pi] = '\0';
        if (i >= len || decls[i] != ':') { ++i; continue; }
        ++i;
        while (i < len && (decls[i] == ' ' || decls[i] == '\t')) ++i;
        char val[48]{};
        size_t vi = 0;
        while (i < len && decls[i] != ';') {
            if (vi + 1 < sizeof(val)) val[vi++] = decls[i];
            ++i;
        }
        while (vi > 0 && (val[vi - 1] == ' ' || val[vi - 1] == '\t' || val[vi - 1] == '\r' || val[vi - 1] == '\n')) --vi;
        val[vi] = '\0';

        bool col_ok = false;
        if (eq_ci(prop, "color")) {
            const uint32_t c = parse_css_color(val, &col_ok);
            if (col_ok) { rule.has_color = true; rule.color_rgb = c; }
        } else if (eq_ci(prop, "background") || eq_ci(prop, "background-color")) {
            const uint32_t c = parse_css_color(val, &col_ok);
            if (col_ok) { rule.has_bg = true; rule.bg_rgb = c; }
        } else if (eq_ci(prop, "display") && eq_ci(val, "none")) {
            rule.hidden = true;
        } else if (eq_ci(prop, "padding")) {
            int32_t px = 0;
            for (size_t k = 0; val[k] >= '0' && val[k] <= '9'; ++k) px = px * 10 + (val[k] - '0');
            if (px > 0 && px <= 32) rule.pad_px = px;
        }
    }
}

size_t parse_css_stylesheet(const char* css, CssRule out_rules[16]) {
    for (int i = 0; i < 16; ++i) out_rules[i] = CssRule{};
    if (!css) return 0;
    size_t count = 0;
    size_t i = 0;
    while (css[i] != '\0' && count < 16) {
        while (css[i] == ' ' || css[i] == '\t' || css[i] == '\r' || css[i] == '\n') ++i;
        if (css[i] == '\0') break;
        char sel[24]{};
        size_t si = 0;
        while (css[i] != '\0' && css[i] != '{') {
            if (si + 1 < sizeof(sel) && css[i] != ' ' && css[i] != '\t' && css[i] != '\r' && css[i] != '\n') {
                sel[si++] = to_lower_c(css[i]);
            }
            ++i;
        }
        sel[si] = '\0';
        if (css[i] != '{') break;
        ++i;
        const size_t body_start = i;
        while (css[i] != '\0' && css[i] != '}') ++i;
        const size_t body_len = i - body_start;
        if (css[i] == '}') ++i;

        if (sel[0] != '\0') {
            CssRule& r = out_rules[count++];
            r.used = true;
            copy_text(r.selector, sel, sizeof(r.selector));
            parse_css_declarations(css + body_start, body_len, r);
        }
    }
    return count;
}

// ---------- Freestanding JavaScript Interpreter ----------

struct JsVar {
    bool used;
    bool is_str;
    char name[24];
    int64_t num_val;
    char str_val[64];
};

struct JsVm {
    const char* src;
    size_t pos;
    JsVar vars[24];
    char* out;
    size_t out_cap;
    size_t ops;
    bool error;

    void skip_ws() {
        while (src[pos] != '\0') {
            if (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n') {
                ++pos;
            } else if (src[pos] == '/' && src[pos + 1] == '/') {
                while (src[pos] != '\0' && src[pos] != '\n') ++pos;
            } else {
                break;
            }
        }
    }

    bool match_kw(const char* kw) {
        skip_ws();
        size_t i = 0;
        while (kw[i] != '\0' && src[pos + i] == kw[i]) ++i;
        if (kw[i] != '\0') return false;
        const char next = src[pos + i];
        if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
            (next >= '0' && next <= '9') || next == '_') {
            return false;
        }
        pos += i;
        return true;
    }

    JsVar* find_var(const char* name, bool create) {
        for (int i = 0; i < 24; ++i) {
            if (vars[i].used && eq_ci(vars[i].name, name)) return &vars[i];
        }
        if (!create) return nullptr;
        for (int i = 0; i < 24; ++i) {
            if (!vars[i].used) {
                vars[i] = JsVar{};
                vars[i].used = true;
                copy_text(vars[i].name, name, sizeof(vars[i].name));
                return &vars[i];
            }
        }
        return nullptr;
    }

    struct Val {
        bool is_str = false;
        int64_t num = 0;
        char str[64]{};
    };

    void append_val(const Val& v) {
        if (v.is_str) {
            append_text(out, out_cap, v.str);
        } else {
            char buf[24]{};
            int64_t n = v.num;
            size_t bi = 0;
            if (n < 0) { buf[bi++] = '-'; n = -n; }
            if (n == 0) { buf[bi++] = '0'; }
            else {
                char rev[24]{};
                size_t ri = 0;
                while (n > 0 && ri < sizeof(rev)) { rev[ri++] = static_cast<char>('0' + (n % 10)); n /= 10; }
                while (ri > 0) buf[bi++] = rev[--ri];
            }
            buf[bi] = '\0';
            append_text(out, out_cap, buf);
        }
    }

    Val parse_primary() {
        skip_ws();
        Val v{};
        const char ch = src[pos];
        if (ch == '\0') return v;
        if (ch == '(') {
            ++pos;
            v = parse_expr();
            skip_ws();
            if (src[pos] == ')') ++pos;
            return v;
        }
        if (ch == '!') {
            ++pos;
            Val r = parse_primary();
            v.num = (r.num == 0 && !r.is_str) ? 1 : 0;
            return v;
        }
        if (ch == '-') {
            ++pos;
            Val r = parse_primary();
            v.num = -r.num;
            return v;
        }
        if (ch == '\'' || ch == '"') {
            const char q = src[pos++];
            v.is_str = true;
            size_t si = 0;
            while (src[pos] != '\0' && src[pos] != q) {
                if (si + 1 < sizeof(v.str)) v.str[si++] = src[pos];
                ++pos;
            }
            v.str[si] = '\0';
            if (src[pos] == q) ++pos;
            return v;
        }
        if (ch >= '0' && ch <= '9') {
            int64_t n = 0;
            while (src[pos] >= '0' && src[pos] <= '9') {
                n = n * 10 + (src[pos++] - '0');
            }
            v.num = n;
            return v;
        }
        char ident[48]{};
        size_t ii = 0;
        while ((src[pos] >= 'a' && src[pos] <= 'z') || (src[pos] >= 'A' && src[pos] <= 'Z') ||
               (src[pos] >= '0' && src[pos] <= '9') || src[pos] == '_' || src[pos] == '.') {
            if (ii + 1 < sizeof(ident)) ident[ii++] = src[pos];
            ++pos;
        }
        ident[ii] = '\0';
        if (eq_ci(ident, "true")) { v.num = 1; return v; }
        if (eq_ci(ident, "false")) { v.num = 0; return v; }
        skip_ws();
        if (src[pos] == '(') {
            ++pos;
            Val arg1{};
            skip_ws();
            if (src[pos] != ')') arg1 = parse_expr();
            Val arg2{};
            skip_ws();
            if (src[pos] == ',') { ++pos; arg2 = parse_expr(); }
            skip_ws();
            if (src[pos] == ')') ++pos;

            if (eq_ci(ident, "console.log") || eq_ci(ident, "document.write")) {
                append_val(arg1);
                if (eq_ci(ident, "console.log")) append_text(out, out_cap, "\n");
                return v;
            }
            if (eq_ci(ident, "Math.abs")) { v.num = (arg1.num < 0) ? -arg1.num : arg1.num; return v; }
            if (eq_ci(ident, "Math.max")) { v.num = (arg1.num > arg2.num) ? arg1.num : arg2.num; return v; }
            if (eq_ci(ident, "Math.min")) { v.num = (arg1.num < arg2.num) ? arg1.num : arg2.num; return v; }
            return v;
        }
        if (JsVar* vr = find_var(ident, false)) {
            v.is_str = vr->is_str;
            v.num = vr->num_val;
            if (v.is_str) copy_text(v.str, vr->str_val, sizeof(v.str));
        }
        return v;
    }

    Val parse_mul() {
        Val lhs = parse_primary();
        for (;;) {
            skip_ws();
            const char op = src[pos];
            if (op != '*' && op != '/' && op != '%') break;
            ++pos;
            Val rhs = parse_primary();
            if (op == '*') lhs.num *= rhs.num;
            else if (op == '/') lhs.num = (rhs.num != 0) ? (lhs.num / rhs.num) : 0;
            else lhs.num = (rhs.num != 0) ? (lhs.num % rhs.num) : 0;
        }
        return lhs;
    }

    Val parse_add() {
        Val lhs = parse_mul();
        for (;;) {
            skip_ws();
            const char op = src[pos];
            if (op != '+' && op != '-') break;
            ++pos;
            Val rhs = parse_mul();
            if (op == '+' && (lhs.is_str || rhs.is_str)) {
                Val comb{};
                comb.is_str = true;
                append_text(comb.str, sizeof(comb.str), lhs.is_str ? lhs.str : "");
                if (!lhs.is_str) {
                    char nb[24]{}; int64_t n = lhs.num; size_t ni = 0;
                    if (n == 0) nb[ni++] = '0';
                    else { char rev[24]{}; size_t ri = 0; if (n < 0) { nb[ni++] = '-'; n = -n; } while (n > 0) { rev[ri++] = '0' + (n % 10); n /= 10; } while (ri) nb[ni++] = rev[--ri]; }
                    nb[ni] = '\0'; append_text(comb.str, sizeof(comb.str), nb);
                }
                if (rhs.is_str) append_text(comb.str, sizeof(comb.str), rhs.str);
                else {
                    char nb[24]{}; int64_t n = rhs.num; size_t ni = 0;
                    if (n == 0) nb[ni++] = '0';
                    else { char rev[24]{}; size_t ri = 0; if (n < 0) { nb[ni++] = '-'; n = -n; } while (n > 0) { rev[ri++] = '0' + (n % 10); n /= 10; } while (ri) nb[ni++] = rev[--ri]; }
                    nb[ni] = '\0'; append_text(comb.str, sizeof(comb.str), nb);
                }
                lhs = comb;
            } else {
                lhs.num = (op == '+') ? (lhs.num + rhs.num) : (lhs.num - rhs.num);
            }
        }
        return lhs;
    }

    Val parse_cmp() {
        Val lhs = parse_add();
        skip_ws();
        int kind = 0;
        if (src[pos] == '=' && src[pos + 1] == '=') { pos += (src[pos + 2] == '=') ? 3 : 2; kind = 1; }
        else if (src[pos] == '!' && src[pos + 1] == '=') { pos += (src[pos + 2] == '=') ? 3 : 2; kind = 2; }
        else if (src[pos] == '<' && src[pos + 1] == '=') { pos += 2; kind = 3; }
        else if (src[pos] == '>' && src[pos + 1] == '=') { pos += 2; kind = 4; }
        else if (src[pos] == '<') { ++pos; kind = 5; }
        else if (src[pos] == '>') { ++pos; kind = 6; }
        if (kind == 0) return lhs;
        Val rhs = parse_add();
        Val r{};
        if (kind == 1) r.num = (lhs.num == rhs.num) ? 1 : 0;
        else if (kind == 2) r.num = (lhs.num != rhs.num) ? 1 : 0;
        else if (kind == 3) r.num = (lhs.num <= rhs.num) ? 1 : 0;
        else if (kind == 4) r.num = (lhs.num >= rhs.num) ? 1 : 0;
        else if (kind == 5) r.num = (lhs.num < rhs.num) ? 1 : 0;
        else if (kind == 6) r.num = (lhs.num > rhs.num) ? 1 : 0;
        return r;
    }

    Val parse_expr() {
        Val lhs = parse_cmp();
        for (;;) {
            skip_ws();
            if (src[pos] == '&' && src[pos + 1] == '&') { pos += 2; Val r = parse_cmp(); lhs.num = (lhs.num && r.num) ? 1 : 0; }
            else if (src[pos] == '|' && src[pos + 1] == '|') { pos += 2; Val r = parse_cmp(); lhs.num = (lhs.num || r.num) ? 1 : 0; }
            else break;
        }
        return lhs;
    }

    void skip_stmt_or_block() {
        skip_ws();
        if (src[pos] == '{') {
            int depth = 0;
            do {
                if (src[pos] == '{') ++depth;
                else if (src[pos] == '}') --depth;
                ++pos;
            } while (src[pos] != '\0' && depth > 0);
        } else {
            while (src[pos] != '\0' && src[pos] != ';' && src[pos] != '\n') ++pos;
            if (src[pos] == ';') ++pos;
        }
    }

    void exec_stmt() {
        if (++ops > 1024 || error) return;
        skip_ws();
        if (src[pos] == '\0') return;
        if (src[pos] == ';') { ++pos; return; }
        if (src[pos] == '{') {
            ++pos;
            while (src[pos] != '\0') {
                skip_ws();
                if (src[pos] == '}') { ++pos; break; }
                exec_stmt();
            }
            return;
        }
        if (match_kw("if")) {
            skip_ws();
            if (src[pos] == '(') ++pos;
            const Val cond = parse_expr();
            skip_ws();
            if (src[pos] == ')') ++pos;
            if (cond.num != 0 || (cond.is_str && cond.str[0] != '\0')) {
                exec_stmt();
                if (match_kw("else")) skip_stmt_or_block();
            } else {
                skip_stmt_or_block();
                if (match_kw("else")) exec_stmt();
            }
            return;
        }
        if (match_kw("while")) {
            skip_ws();
            const size_t cond_pos = pos;
            for (int iter = 0; iter < 128 && ++ops < 1024; ++iter) {
                pos = cond_pos;
                if (src[pos] == '(') ++pos;
                const Val cond = parse_expr();
                skip_ws();
                if (src[pos] == ')') ++pos;
                if (cond.num == 0) { skip_stmt_or_block(); break; }
                exec_stmt();
            }
            return;
        }
        const bool is_decl = match_kw("let") || match_kw("var") || match_kw("const");
        skip_ws();
        const size_t saved = pos;
        char vname[24]{};
        size_t vi = 0;
        while ((src[pos] >= 'a' && src[pos] <= 'z') || (src[pos] >= 'A' && src[pos] <= 'Z') ||
               (src[pos] >= '0' && src[pos] <= '9') || src[pos] == '_') {
            if (vi + 1 < sizeof(vname)) vname[vi++] = src[pos];
            ++pos;
        }
        vname[vi] = '\0';
        skip_ws();
        if (vi > 0 && src[pos] == '=' && src[pos + 1] != '=') {
            ++pos;
            const Val rhs = parse_expr();
            if (JsVar* vr = find_var(vname, true)) {
                vr->is_str = rhs.is_str;
                vr->num_val = rhs.num;
                if (rhs.is_str) copy_text(vr->str_val, rhs.str, sizeof(vr->str_val));
            }
            (void)is_decl;
        } else {
            pos = saved;
            (void)parse_expr();
        }
        skip_ws();
        if (src[pos] == ';') ++pos;
    }
};

// ---------- HTML/CSS Box Layout Renderer ----------

void render_html_document(const char* html) {
    if (!html) return;

    // 1. Parse embedded <style> rules
    CssRule rules[16]{};
    size_t rule_count = 0;
    for (size_t i = 0; html[i] != '\0'; ++i) {
        if (begins(&html[i], "<style")) {
            while (html[i] != '\0' && html[i] != '>') ++i;
            if (html[i] == '>') ++i;
            const size_t s0 = i;
            while (html[i] != '\0' && !begins(&html[i], "</style")) ++i;
            static char css_buf[1024]{};
            const size_t clen = (i - s0 < sizeof(css_buf) - 1) ? (i - s0) : (sizeof(css_buf) - 1);
            for (size_t k = 0; k < clen; ++k) css_buf[k] = html[s0 + k];
            css_buf[clen] = '\0';
            rule_count = parse_css_stylesheet(css_buf, rules);
            break;
        }
    }

    const bool gfx = drivers::fb_console::is_active();
    int32_t cur_y = 68;
    const int32_t box_x = 48;
    const int32_t box_w = gfx ? static_cast<int32_t>(drivers::fb_console::width_px()) - 96 : 600;
    uint32_t body_bg = 0x162436u;
    uint32_t body_fg = 0xEAF2FCu;
    for (size_t r = 0; r < rule_count; ++r) {
        if (eq_ci(rules[r].selector, "body")) {
            if (rules[r].has_bg) body_bg = rules[r].bg_rgb;
            if (rules[r].has_color) body_fg = rules[r].color_rgb;
        }
    }
    if (gfx) {
        drivers::fb_console::fill_rect_px(box_x - 12, cur_y - 12, box_w + 24, 500, body_bg);
        drivers::fb_console::draw_rect_outline_px(box_x - 12, cur_y - 12, box_w + 24, 500, 0x3E72A8u);
    }

    char cur_tag[16] = "body";
    bool in_script = false;
    bool in_style = false;
    char text_line[160]{};
    size_t tlen = 0;
    char js_output[512]{};

    auto flush_line = [&]() {
        while (tlen > 0 && (text_line[tlen - 1] == ' ' || text_line[tlen - 1] == '\t')) --tlen;
        text_line[tlen] = '\0';
        if (tlen == 0) return;

        uint32_t fg = body_fg;
        uint32_t bg = body_bg;
        bool hidden = false;
        if (eq_ci(cur_tag, "h1") || eq_ci(cur_tag, "h2")) fg = 0xFFE070u;
        else if (eq_ci(cur_tag, "a")) fg = 0x60C8FFu;
        for (size_t r = 0; r < rule_count; ++r) {
            if (eq_ci(rules[r].selector, cur_tag)) {
                if (rules[r].has_color) fg = rules[r].color_rgb;
                if (rules[r].has_bg) bg = rules[r].bg_rgb;
                if (rules[r].hidden) hidden = true;
            }
        }
        if (!hidden) {
            if (gfx && cur_y + 24 < static_cast<int32_t>(drivers::fb_console::height_px()) - 48) {
                if (bg != body_bg) drivers::fb_console::fill_rect_px(box_x, cur_y - 2, box_w, 22, bg);
                drivers::fb_console::draw_text_px(box_x + 4, cur_y, text_line, fg, bg, true);
                cur_y += (eq_ci(cur_tag, "h1") ? 28 : 20);
            }
            console_write_line(text_line);
        }
        tlen = 0;
        text_line[0] = '\0';
    };

    for (size_t i = 0; html[i] != '\0'; ++i) {
        if (html[i] == '<') {
            if (begins(&html[i], "<script")) {
                flush_line();
                in_script = true;
                while (html[i] != '\0' && html[i] != '>') ++i;
                if (html[i] == '>') ++i;
                const size_t js0 = i;
                while (html[i] != '\0' && !begins(&html[i], "</script")) ++i;
                static char js_buf[1024]{};
                const size_t jlen = (i - js0 < sizeof(js_buf) - 1) ? (i - js0) : (sizeof(js_buf) - 1);
                for (size_t k = 0; k < jlen; ++k) js_buf[k] = html[js0 + k];
                js_buf[jlen] = '\0';
                (void)execute_javascript_sandbox(js_buf, js_output, sizeof(js_output));
                while (html[i] != '\0' && html[i] != '>') ++i;
                in_script = false;
                continue;
            }
            if (begins(&html[i], "<style")) {
                in_style = true;
                while (html[i] != '\0' && !begins(&html[i], "</style")) ++i;
                while (html[i] != '\0' && html[i] != '>') ++i;
                in_style = false;
                continue;
            }
            flush_line();
            ++i;
            bool closing = (html[i] == '/');
            if (closing) ++i;
            size_t ti = 0;
            char tag[16]{};
            while (html[i] != '\0' && html[i] != '>' && html[i] != ' ') {
                if (ti + 1 < sizeof(tag)) tag[ti++] = to_lower_c(html[i]);
                ++i;
            }
            tag[ti] = '\0';
            while (html[i] != '\0' && html[i] != '>') ++i;
            if (!closing && tag[0] != '\0') copy_text(cur_tag, tag, sizeof(cur_tag));
            else if (closing) copy_text(cur_tag, "body", sizeof(cur_tag));
            continue;
        }
        if (in_script || in_style) continue;
        char c = html[i];
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (tlen == 0 || text_line[tlen - 1] == ' ')) continue;
        if (tlen + 1 < sizeof(text_line)) text_line[tlen++] = c;
        else flush_line();
    }
    flush_line();

    if (js_output[0] != '\0') {
        console_write("[JS Output] ");
        console_write_line(js_output);
        if (gfx && cur_y + 24 < static_cast<int32_t>(drivers::fb_console::height_px()) - 48) {
            drivers::fb_console::draw_text_px(box_x + 4, cur_y + 6, js_output, 0x80F5A8u, body_bg, true);
        }
    }
}

} // namespace

bool parse_url(const char* url, UrlInfo* info) {
    if (url == nullptr || info == nullptr) return false;
    info->https = begins(url, "https://");
    const char* start = info->https ? url + 8 : (begins(url, "http://") ? url + 7 : nullptr);
    if (start == nullptr || *start == 0) return false;
    info->port = info->https ? 443 : 80;

    size_t host_length = 0;
    while (start[host_length] != 0 && start[host_length] != '/' && start[host_length] != ':' &&
           host_length + 1 < sizeof(info->host)) {
        info->host[host_length] = start[host_length];
        ++host_length;
    }
    info->host[host_length] = 0;

    size_t after_host = host_length;
    if (start[after_host] == ':') {
        ++after_host;
        uint32_t port = 0;
        while (start[after_host] >= '0' && start[after_host] <= '9') {
            port = port * 10 + static_cast<uint32_t>(start[after_host] - '0');
            ++after_host;
        }
        if (port > 0 && port <= 65535) info->port = static_cast<uint16_t>(port);
    }

    copy_text(info->path, start + after_host, sizeof(info->path));
    if (info->path[0] == 0) copy_text(info->path, "/", sizeof(info->path));
    return true;
}

SecurityState check_connection(const UrlInfo* info, const char* certificate_pem) {
    SecurityState state{};
    if (info == nullptr) return state;
    state.secure_scheme = info->https;
    state.certificate_checked = certificate_pem != nullptr;
    certs::Store store{};
    certs::initialize(&store);
    state.certificate_trusted = certificate_pem != nullptr && certs::is_trusted(&store, certificate_pem);
    state.connection_authenticated = state.secure_scheme && state.certificate_checked && state.certificate_trusted;
    return state;
}

size_t render_css_preview(const char* css, char* output, size_t capacity) {
    if (css == nullptr || output == nullptr || capacity == 0) return 0;
    CssRule rules[16]{};
    const size_t n = parse_css_stylesheet(css, rules);
    copy_text(output, "CSS rules: ", capacity);
    char nb[8]{ static_cast<char>('0' + (n > 9 ? 9 : n)), '\0' };
    append_text(output, capacity, nb);
    if (n > 0) {
        append_text(output, capacity, " (first=");
        append_text(output, capacity, rules[0].selector);
        append_text(output, capacity, ")");
    }
    size_t len = 0;
    while (output[len] != '\0') ++len;
    return len;
}

bool execute_javascript_sandbox(const char* source, char* output, size_t capacity) {
    if (source == nullptr || output == nullptr || capacity == 0) return false;
    if (begins(source, "eval(") || begins(source, "document.cookie") || begins(source, "fetch(")) return false;
    output[0] = '\0';
    JsVm vm{};
    vm.src = source;
    vm.out = output;
    vm.out_cap = capacity;
    while (vm.src[vm.pos] != '\0' && vm.ops < 1024 && !vm.error) {
        vm.exec_stmt();
    }
    if (output[0] == '\0') {
        copy_text(output, "JS executed (0 stdout bytes).", capacity);
    }
    return true;
}

void browser_ui() {
    console_write_line("+---------------- TristOS Web Browser (TLS 1.3 + HTML/CSS/JS) ----------------+");
    console_write_line("Enter URL (http:// or https://), 'demo' for local engine test, or blank to return.");
    for (;;) {
        char url[128];
        console_write("URL> ");
        console_read_line(url, sizeof(url));
        if (url[0] == 0) return;

        if (eq_ci(url, "demo")) {
            static constexpr const char kDemoDoc[] =
                "<style>body{background:#122436;color:#EEF6FF;} h1{color:#FFE070;} p{color:#BEE8FF;}</style>"
                "<h1>TristOS Layout & JS Engine</h1>"
                "<p>CSS box layout + JavaScript VM running locally.</p>"
                "<script>let x = 6 * 7; console.log('JS computed: ' + x);</script>";
            render_html_document(kDemoDoc);
            continue;
        }

        UrlInfo info{};
        if (!parse_url(url, &info)) {
            console_write_line("Invalid URL. Use http:// or https://.");
            continue;
        }

        console_write("Host: "); console_write(info.host);
        console_write(" | Path: "); console_write_line(info.path);

        if (!net::is_initialized()) {
            console_write_line("Network offline (no active NIC). Rendering local HTML/CSS/JS preview:");
            char css_preview[96];
            render_css_preview("body { color: white; background: navy; } h1 { color: yellow; }", css_preview, sizeof(css_preview));
            console_write_line(css_preview);
            char js_result[128];
            (void)execute_javascript_sandbox("let a = 19; let b = 23; console.log('Offline JS sum=' + (a + b));", js_result, sizeof(js_result));
            console_write_line(js_result);
            continue;
        }

        net::Ipv4Address ip{};
        if (!net::resolve_dns_a(info.host, &ip)) {
            console_write_line("DNS lookup failed for host.");
            continue;
        }
        char ip_str[20];
        net::format_ipv4(ip, ip_str, sizeof(ip_str));
        console_write("Resolved IP: "); console_write_line(ip_str);

        static char http_buf[4096];
        size_t resp_len = 0;
        if (info.https) {
            tls::HandshakeSummary hs{};
            const tls::Status tst = tls::https_get(ip, info.port, info.host, info.path,
                                                   http_buf, sizeof(http_buf), &resp_len, &hs);
            if (tst != tls::Status::Ok) {
                console_write("TLS 1.3 handshake/fetch error: ");
                console_write_line(tls::status_to_string(tst));
                continue;
            }
            console_write("TLS 1.3 cipher=0x"); console_write_hex(hs.cipher_suite);
            if (hs.cert_seen) {
                console_write(" cert="); console_write(hs.cert_subject);
                console_write(hs.cert_trusted ? " [TRUSTED]" : " [UNTRUSTED_CA]");
            }
            console_write_line("");
        } else {
            if (!net::http_get(ip, info.port, info.host, info.path, http_buf, sizeof(http_buf), &resp_len)) {
                console_write_line("HTTP connection failed or timed out.");
                continue;
            }
        }

        const char* body = http_buf;
        for (size_t i = 0; i + 3 < resp_len; ++i) {
            if (http_buf[i] == '\r' && http_buf[i + 1] == '\n' && http_buf[i + 2] == '\r' && http_buf[i + 3] == '\n') {
                body = &http_buf[i + 4];
                break;
            }
        }
        console_write_line("--- Rendered Page ---");
        render_html_document(body);
        console_write_line("---------------------");
    }
}

} // namespace trist::web
