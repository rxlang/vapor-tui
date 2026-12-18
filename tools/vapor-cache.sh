#!/usr/bin/env bash
# -*- coding: utf-8 -*-
# vapor-cache.sh — 无 ccache 时的轻量编译缓存（clean 后仍可命中）。
# 用法与 ccache 一致：vapor-cache.sh <compiler> <编译参数...>
# key = sha256(编译器版本 + 完整命令行 + 源文件 + 全部公共头/第三方头内容)
# 命中：复制 .build-cache/<key>.o 与 .build-cache/<key>.d 到 -o 指定位置。
# 未命中：正常编译（含 -MMD -MP 生成 .d），成功后把 .o/.d 存进缓存。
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

KEY_INPUT="$(mktemp)"
trap 'rm -f "$KEY_INPUT"' EXIT
{
    "$CC" --version 2>/dev/null | head -2 || true
    printf 'ARGS:'; printf ' %q' "${ARGS[@]}"; printf '\n'
    [[ -f "$SRC" ]] && cat "$SRC"
    # 头文件依赖整体进 key：改任何头都会让所有受影响源重算（正确性优先于命中率）
    for h in "$ROOT"/include/vapor/*.h "$ROOT"/third_party/*.h; do
        [[ -f "$h" ]] && { printf 'H:%s\n' "$h"; cat "$h"; }
    done
} > "$KEY_INPUT"
KEY="$(sha256sum "$KEY_INPUT" | cut -d' ' -f1)"
CO="$CACHE/$KEY.o"
CD="$CACHE/$KEY.d"
DEP="${OUT%.o}.d"

if [[ -f "$CO" ]]; then
    cp "$CO" "$OUT"
    if [[ -f "$CD" ]]; then cp "$CD" "$DEP"; fi
    printf 'cache-hit  %s\n' "$(basename "$OUT")" >&2
    exit 0
fi

"$CC" "${ARGS[@]}"
[[ -f "$OUT" ]] && cp "$OUT" "$CO"
[[ -f "$DEP" ]] && cp "$DEP" "$CD"
printf 'cache-miss %s\n' "$(basename "$OUT")" >&2

# 缓存上限：超过 400 个条目时按时间删最旧的一半
COUNT=$(find "$CACHE" -maxdepth 1 -name '*.o' | wc -l)
if (( COUNT > 400 )); then
    find "$CACHE" -maxdepth 1 -name '*.o' -printf '%T@ %p\n' | sort -n | head -n 200 \
        | cut -d' ' -f2- | while read -r old; do rm -f "$old" "${old%.o}.d"; done
fi
