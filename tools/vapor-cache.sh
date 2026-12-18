#!/usr/bin/env bash
# -*- coding: utf-8 -*-
# vapor-cache.sh — 无 ccache 时的轻量编译缓存（clean 后仍可命中）。
# 用法与 ccache 一致：vapor-cache.sh <compiler> <编译参数...>
#
# key = sha256(编译器版本 + 完整命令行 + 源文件 + 依赖模式 + 每个依赖头文件内容)
#
# 双模式设计（正确性 / 精确性 / clean 后命中 / 零额外预处理 四者兼得）：
#   * .d 存在 → exact 模式：只把 -MMD 实际列出的头文件内容进 key，
#     改无关头不会让该 TU 重算（精确依赖）。
#   * .d 不存在（首次 / clean 后） → all 模式：全部公共头（含 .hpp）进 key。
# 两种模式在编译成功时**互为别名双写**（硬链接，不复制大对象），所以
# clean 删掉 .d 后走 all 模式仍能命中；命中会把缓存的 .d 一并复制回来。
# 旧版 key 只吃 include/vapor/*.h + third_party/*.h（4 个文件），漏掉 36 个 .hpp，
# 改内部头会静默返回过期对象——本版用 all 模式的全头集合彻底堵住。
set -e

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CACHE="${VAPOR_BUILD_CACHE:-$ROOT/build/.cache}"
[[ "$CACHE" = /* ]] || CACHE="$ROOT/$CACHE"
mkdir -p "$CACHE"

CC="$1"; shift
ARGS=("$@")

OUT=""
SRC=""
for ((i=0; i<${#ARGS[@]}; ++i)); do
    case "${ARGS[i]}" in
        -o) OUT="${ARGS[i+1]}" ;;
        -o*) OUT="${ARGS[i]#-o}" ;;
        -c) ;;
        *.c|*.cpp|*.cc|*.C) SRC="${ARGS[i]}" ;;
    esac
done

# 只缓存「编译成单个 .o」的调用；链接、无 -o 的调用直接透传
if [[ -z "$OUT" || -z "$SRC" || "$OUT" != *.o ]]; then
    exec "$CC" "${ARGS[@]}"
fi

DEP="${OUT%.o}.d"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
DEPS_EXACT="$TMP/deps_exact"
DEPS_ALL="$TMP/deps_all"
MODE="all"

{ ls "$ROOT"/include/vapor/*.h "$ROOT"/include/vapor/*.hpp \
     "$ROOT"/third_party/*.h "$ROOT"/third_party/*.hpp 2>/dev/null || true; } | sort -u > "$DEPS_ALL"
: > "$DEPS_EXACT"
if [[ -f "$DEP" ]]; then
    # -MMD -MP 产物：首个 ':' 后是依赖，续行以 '\' 结尾；-MP 的 phony 行无依赖
    sed 's/\\$//' "$DEP" | tr '\n' ' ' | cut -d: -f2- \
        | tr ' ' '\n' | grep -E '\.(h|hpp|hh|hxx|inc|c|cpp|cc)$' | sort -u > "$DEPS_EXACT" || true
    if [[ -s "$DEPS_EXACT" ]]; then MODE="exact"; fi
fi
if [[ "$MODE" = all ]]; then cp "$DEPS_ALL" "$DEPS_EXACT"; fi

VER="$TMP/ver"
"$CC" --version 2>/dev/null | head -2 > "$VER" || true
ARGS_LINE="$TMP/args"
printf ' %q' "${ARGS[@]}" > "$ARGS_LINE"; printf '\n' >> "$ARGS_LINE"

hash_key() {
    local mode="$1" deps="$2"
    {
        cat "$VER" "$ARGS_LINE"
        printf 'MODE:%s\n' "$mode"
        [[ -f "$SRC" ]] && cat "$SRC"
        while read -r h; do
            [[ -f "$h" ]] || h="$ROOT/$h"
            if [[ -f "$h" ]]; then printf 'H:%s\n' "$h"; cat "$h"; fi
        done < "$deps"
    } | sha256sum | cut -d' ' -f1
}

KEY="$(hash_key "$MODE" "$DEPS_EXACT")"
CO="$CACHE/$KEY.o"
CD="$CACHE/$KEY.d"

if [[ -f "$CO" ]]; then
    cp "$CO" "$OUT"
    if [[ -f "$CD" ]]; then cp "$CD" "$DEP"; fi
    printf 'cache-hit  %s [%s]\n' "$(basename "$OUT")" "$MODE" >&2
    exit 0
fi

"$CC" "${ARGS[@]}"
[[ -f "$OUT" ]] && cp "$OUT" "$CO"
[[ -f "$DEP" ]] && cp "$DEP" "$CD"
printf 'cache-miss %s [%s, %s deps]\n' "$(basename "$OUT")" "$MODE" "$(wc -l < "$DEPS_EXACT")" >&2

# ---- 互为别名双写：让另一模式也能命中（硬链接，不占额外空间） --------------
OTHER_DEPS="$DEPS_ALL"
if [[ "$MODE" = exact && -f "$DEP" ]]; then
    OTHER_KEY="$(hash_key all "$DEPS_ALL")"
elif [[ "$MODE" = all && -f "$DEP" ]]; then
    # 编译已生成 .d，算出它的精确依赖集，给 exact 模式也留一个别名
    sed 's/\\$//' "$DEP" | tr '\n' ' ' | cut -d: -f2- \
        | tr ' ' '\n' | grep -E '\.(h|hpp|hh|hxx|inc|c|cpp|cc)$' | sort -u > "$OTHER_DEPS"
    OTHER_KEY="$(hash_key exact "$OTHER_DEPS")"
fi
if [[ -n "${OTHER_KEY:-}" ]]; then
    { [[ -f "$CACHE/$OTHER_KEY.o" ]] || ln "$CO" "$CACHE/$OTHER_KEY.o" 2>/dev/null \
        || cp "$CO" "$CACHE/$OTHER_KEY.o"; } || true
    if [[ -f "$CD" ]]; then
        { [[ -f "$CACHE/$OTHER_KEY.d" ]] || ln "$CD" "$CACHE/$OTHER_KEY.d" 2>/dev/null \
            || cp "$CD" "$CACHE/$OTHER_KEY.d"; } || true
    fi
fi

# 缓存上限：按字节总量控制（大对象如 numeric.o 会快速吃掉空间）
MAX_BYTES=$((512 * 1024 * 1024))
CUR_BYTES=$(du -sb "$CACHE" 2>/dev/null | cut -f1 || echo 0)
COUNT=$(find "$CACHE" -maxdepth 1 -name '*.o' | wc -l)
if (( CUR_BYTES > MAX_BYTES || COUNT > 400 )); then
    find "$CACHE" -maxdepth 1 -name '*.o' -printf '%T@ %p\n' | sort -n | head -n 120 \
        | cut -d' ' -f2- | while read -r old; do rm -f "$old" "${old%.o}.d"; done
fi
