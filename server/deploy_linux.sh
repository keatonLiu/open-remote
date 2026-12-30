#!/usr/bin/env bash
set -euo pipefail

echo "=== Building OpenRemote C++ High-Performance Server for Linux ==="
mkdir -p build
g++ -O3 -std=c++23 -Wall -Wextra -pthread -I../common src/main.cpp -o build/openremote_server

echo "Build complete: $(pwd)/build/openremote_server"
echo ""
echo "Firewall ports to open in Alibaba Cloud Security Group:"
echo "  TCP 21116 (Signaling)"
echo "  UDP 21115 (STUN #1)"
echo "  UDP 21118 (STUN #2 for Symmetric NAT detection)"
echo "  UDP 21117 (High-speed UDP Relay)"
echo ""
echo "Run directly:"
echo "  ./build/openremote_server --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117"
echo ""
echo "Or install as systemd service (run as root):"
cat <<'EOF'
cat >/etc/systemd/system/openremote-server.service <<UNIT
[Unit]
Description=OpenRemote Signaling, STUN & UDP Relay Server
After=network.target

[Service]
ExecStart=/opt/openremote/openremote_server --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117
Restart=always
RestartSec=2
LimitNOFILE=65535

[Install]
WantedBy=multi-user.target
UNIT
systemctl daemon-reload && systemctl enable --now openremote-server
EOF
