#!/bin/bash
# Update an installed node service with new files, KEEPING its settings
# (/etc/default/acoustic-node is not touched; install_node_service.sh would overwrite it).
#   sudo ./update_node_service.sh
# Run from a folder holding the new files. Copies whichever of these are present:
#   node r5_start.sh mcspi_power_on.sh r5cap_ctl r5capture-mcspi.elf acoustic-node.service
# Then restarts the service and shows its first log lines.
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
cd "$(dirname "$0")" || exit 1
DIR=/opt/acoustic-node
[ -d $DIR ] && [ -f /etc/default/acoustic-node ] || { echo "service not installed: use install_node_service.sh first"; exit 1; }
[ -f node ] || { echo "no 'node' binary in $PWD"; exit 1; }

systemctl stop acoustic-node              # can't overwrite a running binary
mkdir -p $DIR/previous
for f in node r5_start.sh mcspi_power_on.sh r5cap_ctl r5capture-mcspi.elf; do
  if [ -f "$f" ]; then
    [ -f "$DIR/$f" ] && cp "$DIR/$f" "$DIR/previous/$f"   # keep the old one for rollback
    cp "$f" "$DIR/" && echo "updated $f"
  fi
done
chmod +x $DIR/node $DIR/*.sh $DIR/r5cap_ctl 2>/dev/null
if [ -f acoustic-node.service ] && ! cmp -s acoustic-node.service /etc/systemd/system/acoustic-node.service; then
  cp acoustic-node.service /etc/systemd/system/ && systemctl daemon-reload && echo "updated acoustic-node.service"
fi

echo "settings kept (/etc/default/acoustic-node):"
grep -v '^#' /etc/default/acoustic-node | sed 's/^/  /'
systemctl start acoustic-node || { echo "start failed: journalctl -u acoustic-node -n 50"; exit 1; }
sleep 4
systemctl --no-pager --lines=0 status acoustic-node | head -3
journalctl -u acoustic-node --since "-10 s" --no-pager | grep -E 'DSP:|AudioCapture|Connected|error|fail' | tail -8
echo "follow it with: sudo journalctl -u acoustic-node -f"
echo "roll back with: sudo systemctl stop acoustic-node && sudo cp $DIR/previous/* $DIR/ && sudo systemctl start acoustic-node"
