#!/usr/bin/env bash
# drop-table 资源回收检查（验收标准 02-drop-table.md 边界清单中 SQL 用例表达不了的部分）：
#   1. drop 之后数据目录里不再有以该表名命名的文件（元数据 .table、数据 .data、索引 -*.index、大对象 .lob）
#   2. drop 一张表不影响另一张表及其索引
#   3. 重启 observer 后，被删的表仍不存在，并且可以同名重建（含同名索引）
# 用法：bash check_drop_table_resources.sh [observer 路径] [observer.ini 路径]
# 每次运行都使用全新的临时目录，不会碰其它数据。

set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OBSERVER="${1:-$ROOT/build/bin/observer}"
CONFIG="${2:-$ROOT/etc/observer.ini}"

WORK="$(mktemp -d /tmp/miniob_drop_check.XXXXXX)" || exit 2
DB_DIR="$WORK/miniob/db/sys"
FAILED=0

fail() { echo "FAIL: $*"; FAILED=1; }

# 从 stdin 读 SQL，交给 cli 模式的 observer，只保留各条 SQL 的输出行（去掉欢迎信息和空行）
#
# 本机的 observer 启动时偶发卡死（约每 3~6 次一次，停在动态链接器里空转，与被测功能无关）。
# 卡死时进程还没打印欢迎横幅（"Successfully load ..."）也没执行任何 SQL，所以没有横幅就安全地重试。
run_sql() {
  local input raw attempt
  input=$(mktemp "$WORK/in.XXXXXX") && raw=$(mktemp "$WORK/raw.XXXXXX") || return 2
  cat > "$input"
  for attempt in 1 2 3 4 5 6; do
    (cd "$WORK" && timeout 15 "$OBSERVER" -f "$CONFIG" -P cli < "$input" > "$raw" 2>/dev/null)
    grep -q '^Successfully load' "$raw" && break
    echo "note: observer did not start (attempt $attempt), retrying" >&2
  done
  awk 'found && NF { print } /^Successfully load/ { found = 1 }' "$raw"
}

expect_lines() {  # expect_lines <name> <expected> <actual>
  if [ "$2" != "$3" ]; then
    fail "$1"
    echo "--- expected"; echo "$2"; echo "--- actual"; echo "$3"
  fi
}

leftover_files() {  # leftover_files <table>
  ls "$DB_DIR" 2>/dev/null | grep -E "^$1(\.|-)" || true
}

# ---- 第 1 次运行：建两张带索引的表，d6 灌入足够多的宽行以占用多个数据页和索引页，然后删 d6 ----
# 行宽约 200 字节、第二个索引的键也是 200 字节，所以 400 行就能占满十几个页；
# 不要灌几千行：cli 模式每行输入都有历史记录开销，行数一多会慢到超时。
ROWS=400
out1=$({
  echo "create table d6(id int, t_name char(4), pad char(200));"
  echo "create index index_id on d6(id);"
  echo "create index index_pad on d6(pad);"
  for i in $(seq 1 $ROWS); do echo "insert into d6 values($i,'N$((i % 10))','p$i');"; done
  echo "create table k(id int, t_name char(4));"
  echo "create index index_id on k(id);"
  echo "insert into k values(7,'K7');"
  echo "drop table d6;"
  echo "exit"
} | run_sql)
statements=$((3 + ROWS + 3 + 1))
ok_lines=$(printf 'SUCCESS\n%.0s' $(seq 1 $statements))
expect_lines "session 1: every statement (including drop table d6) must be SUCCESS" "$ok_lines" "$out1"

left=$(leftover_files d6)
[ -z "$left" ] || fail "files of dropped table d6 still on disk: $left"
for f in k.table k.data k-index_id.index; do
  [ -e "$DB_DIR/$f" ] || fail "file of untouched table k is gone: $f"
done

# ---- 第 2 次运行（重启）：d6 不存在；可同名重建；k 不受影响 ----
out2=$({
  echo "select * from d6;"
  echo "create table d6(id int, t_name char(4), pad char(200));"
  echo "create index index_id on d6(id);"
  echo "create index index_pad on d6(pad);"
  echo "select * from d6;"
  echo "select * from d6 where id=1;"
  echo "select * from d6 where pad='p5';"
  echo "select * from k where id=7;"
  echo "insert into d6 values(1,'NEW','p1');"
  echo "select * from d6 where id=1;"
  echo "drop table d6;"
  echo "exit"
} | run_sql)
expect2=$(printf '%s\n' \
  "FAILURE" \
  "SUCCESS" \
  "SUCCESS" \
  "SUCCESS" \
  "id | t_name | pad" \
  "id | t_name | pad" \
  "id | t_name | pad" \
  "id | t_name" "7 | K7" \
  "SUCCESS" \
  "id | t_name | pad" "1 | NEW | p1" \
  "SUCCESS")
expect_lines "session 2 (after restart)" "$expect2" "$out2"

left=$(leftover_files d6)
[ -z "$left" ] || fail "files of d6 (recreated then dropped) still on disk: $left"

# ---- 第 3 次运行（再次重启）：d6 又被删了，k 仍然完好 ----
out3=$({
  echo "select * from d6;"
  echo "select * from k where id=7;"
  echo "exit"
} | run_sql)
expect3=$(printf '%s\n' "FAILURE" "id | t_name" "7 | K7")
expect_lines "session 3 (after second restart)" "$expect3" "$out3"

if [ "$FAILED" -eq 0 ]; then
  echo "PASS: drop-table resources are reclaimed ($WORK)"
else
  echo "FAILED (work dir kept for inspection: $WORK)"
fi
exit "$FAILED"
