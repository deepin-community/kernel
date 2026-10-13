#!/bin/bash

# 检查当前目录下所有.c和.h文件的列数是否超过100
# 正确处理tab键（1个tab = 8个空格）

MAX_COLUMNS=100
TAB_WIDTH=8
violated_files=()

echo "正在检查当前目录下的.c和.h文件..."
echo "最大允许列数: $MAX_COLUMNS"
echo "Tab宽度: $TAB_WIDTH 个空格"
echo "----------------------------------------"

# 查找所有.c和.h文件
while IFS= read -r -d '' file; do
    # 使用awk检查每一行的实际列数（将tab转换为空格）
    max_line=$(awk -v max="$MAX_COLUMNS" -v tabwidth="$TAB_WIDTH" '
    function get_actual_length(line) {
        len = 0
        for (i = 1; i <= length(line); i++) {
            char = substr(line, i, 1)
            if (char == "\t") {
                # tab对齐到下一个tabwidth的倍数
                len = len + (tabwidth - (len % tabwidth))
            } else {
                len = len + 1
            }
        }
        return len
    }
    {
        actual_len = get_actual_length($0)
        if (actual_len > max) {
            print NR, actual_len, $0
        }
    }' "$file")
    
    if [ -n "$max_line" ]; then
        violated_files+=("$file")
        echo "文件: $file"
        echo "$max_line" | while IFS= read -r line; do
            line_num=$(echo "$line" | awk '{print $1}')
            col_count=$(echo "$line" | awk '{print $2}')
            echo "  第${line_num}行: ${col_count}列"
        done
        echo "----------------------------------------"
    fi
done < <(find . -type f \( -name "*.c" -o -name "*.h" \) -print0)

# 输出统计结果
echo ""
echo "检查完成!"
echo "违规文件数量: ${#violated_files[@]}"

if [ ${#violated_files[@]} -eq 0 ]; then
    echo "所有文件都符合列数限制要求!"
else
    echo "以下文件存在超过${MAX_COLUMNS}列的行:"
    for file in "${violated_files[@]}"; do
        echo "  - $file"
    done
fi

