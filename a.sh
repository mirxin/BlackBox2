#!/usr/bin/env bash
#
# add_license.sh — 给 Bcore/box-native/src/main/jni 下的 .c/.h 文件添加许可证头
# 用法: bash add_license.sh [项目根目录]
# 默认项目根目录为当前目录

set -euo pipefail

ROOT="${1:-.}"
TARGET_DIR="$ROOT/Bcore/box-native/src/main/jni"

if [[ ! -d "$TARGET_DIR" ]]; then
    echo "错误: 目录不存在: $TARGET_DIR" >&2
    exit 1
fi

read -r -d '' LICENSE <<'EOF' || true
/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
EOF

MARKER='Copyright (C) 2026 Micro(mail@micro.xin)'

added=0
skipped=0

while IFS= read -r -d '' file; do
    if grep -qF "$MARKER" "$file"; then
        echo "跳过 (已含许可证头): $file"
        skipped=$((skipped + 1))
        continue
    fi

    tmp="$(mktemp)"
    {
        printf '%s\n' "$LICENSE"
        cat "$file"
    } > "$tmp"
    mv "$tmp" "$file"

    echo "已添加: $file"
    added=$((added + 1))
done < <(find "$TARGET_DIR" -type f \( -name '*.c' -o -name '*.h' \) -print0 | sort -z)

echo
echo "完成: 添加 $added 个，跳过 $skipped 个。"