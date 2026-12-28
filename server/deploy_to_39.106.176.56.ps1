param(
    [string]$User = "root",
    [string]$ServerHost = "39.106.176.56",
    [int]$SshPort = 22
)

$ErrorActionPreference = "Stop"
$Root = "D:\ProgramData\UURemote"

Write-Host "=== 1/3 Uploading UURemote server files to ${User}@${ServerHost}:/opt/uuremote ===" -ForegroundColor Cyan
ssh -p $SshPort "${User}@${ServerHost}" "mkdir -p /opt/uuremote/common /opt/uuremote/server/src"
scp -P $SshPort (Join-Path $Root "common\protocol.h") "${User}@${ServerHost}:/opt/uuremote/common/"
scp -P $SshPort (Join-Path $Root "server\src\main.cpp") "${User}@${ServerHost}:/opt/uuremote/server/src/"
scp -P $SshPort (Join-Path $Root "server\signal_relay_server.py") "${User}@${ServerHost}:/opt/uuremote/server/"

Write-Host "=== 2/3 Building & installing systemd service on ${ServerHost} ===" -ForegroundColor Cyan
$remoteScript = @'
set -e
cd /opt/uuremote/server
if command -v g++ >/dev/null 2>&1; then
    echo "[DEPLOY] Compiling high-performance C++ uuremote_server..."
    g++ -O3 -std=c++17 -pthread -I../common src/main.cpp -o /opt/uuremote/uuremote_server
    EXEC_CMD="/opt/uuremote/uuremote_server --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117"
else
    echo "[DEPLOY] g++ not found, using zero-dependency Python3 server..."
    chmod +x /opt/uuremote/server/signal_relay_server.py
    EXEC_CMD="/usr/bin/python3 /opt/uuremote/server/signal_relay_server.py --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117"
fi

cat >/etc/systemd/system/uuremote-server.service <<UNIT
[Unit]
Description=UURemote Signaling, STUN & UDP Relay Server
After=network.target

[Service]
ExecStart=${EXEC_CMD}
Restart=always
RestartSec=2
LimitNOFILE=65535

[Install]
WantedBy=multi-user.target
UNIT

systemctl daemon-reload
systemctl enable uuremote-server
systemctl restart uuremote-server
sleep 1
systemctl --no-pager -l status uuremote-server
'@

$tmpSh = Join-Path $env:TEMP "uuremote_deploy.sh"
[System.IO.File]::WriteAllText($tmpSh, ($remoteScript -replace "`r`n", "`n") + "`n", (New-Object System.Text.UTF8Encoding $false))
scp -P $SshPort $tmpSh "${User}@${ServerHost}:/tmp/uuremote_deploy.sh"
Remove-Item -Force $tmpSh -ErrorAction SilentlyContinue
ssh -p $SshPort "${User}@${ServerHost}" "bash /tmp/uuremote_deploy.sh && rm -f /tmp/uuremote_deploy.sh"
if ($LASTEXITCODE -ne 0) { throw "Remote build/deploy failed with exit code $LASTEXITCODE" }

Write-Host "=== 3/3 Done! Remember to open ports in Alibaba Cloud Security Group: ===" -ForegroundColor Green
Write-Host "  TCP 21116 (Signaling)"
Write-Host "  UDP 21115 (STUN #1)"
Write-Host "  UDP 21118 (STUN #2)"
Write-Host "  UDP 21117 (Relay)"
