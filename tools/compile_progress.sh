#!/usr/bin/env bash
# 用法: tools/compile_progress.sh <sketch資料夾> [FQBN]
# arduino-cli 沒有進度條，這裡用 -v 輸出數編譯步驟，總數取上次的結果（首次用估計值）。
sketch=${1:-ho_relay2}
fqbn=${2:-"esp32:esp32:esp32c3:CDCOnBoot=cdc,CPUFreq=160,FlashMode=dio,FlashSize=4M,PartitionScheme=custom,UploadSpeed=921600"}
[ $# -ge 2 ] && shift 2 || shift $#; extra=("$@")
cache="$(dirname "$0")/.compile_total_$sketch"
total=$(cat "$cache" 2>/dev/null || echo 400)
log=$(mktemp)
n=0
arduino-cli compile -v "${extra[@]}" --fqbn "$fqbn" "$sketch" 2>&1 | tee "$log" | while IFS= read -r line; do
  case $line in *" -c "*|*"ar "*|*"-o "*.elf*) n=$((n+1)); [ $n -gt $total ] && total=$n
    pct=$((n*100/total)); fill=$((pct/2))
    printf '\r[%-50s] %3d%% (%d/%d)' "$(printf '#%.0s' $(seq 1 $fill))" "$pct" "$n" "$total";; esac
done
printf "\r[%-50s] 100%%  完成%-20s\n" "$(printf "#%.0s" $(seq 1 50))" ""
grep -E "^(Sketch|全域變數)|error:" "$log"
c=$(grep -cE " -c |ar | -o .*\.elf" "$log"); [ "$c" -gt 100 ] && echo "$c" > "$cache"
rm -f "$log"
