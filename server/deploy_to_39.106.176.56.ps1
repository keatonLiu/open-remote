param(
    [string]$User = "root",
    [string]$ServerHost = "39.106.176.56",
    [int]$SshPort = 22
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

Write-Host "=== 1/3 Uploading OpenRemote server files to ${User}@${ServerHost}:/opt/openremote ===" -ForegroundColor Cyan
ssh -p $SshPort "${User}@${ServerHost}" "mkdir -p /opt/openremote/common /opt/openremote/server/src"
foreach ($header in "protocol.h", "bytes.h", "clock.h") {
    scp -P $SshPort (Join-Path $Root "common\$header") "${User}@${ServerHost}:/opt/openremote/common/"
}
scp -P $SshPort (Join-Path $Root "server\src\main.cpp") "${User}@${ServerHost}:/opt/openremote/server/src/"
scp -P $SshPort (Join-Path $Root "server\signal_relay_server.py") "${User}@${ServerHost}:/opt/openremote/server/"

Write-Host "=== 2/3 Building & installing systemd service on ${ServerHost} ===" -ForegroundColor Cyan
$remoteScript = @'
set -e
cd /opt/openremote/server
if command -v g++ >/dev/null 2>&1; then
    echo "[DEPLOY] Compiling high-performance C++ openremote_server..."
    g++ -O3 -std=c++23 -pthread -I../common src/main.cpp -o /opt/openremote/openremote_server.new # g++ 11 or newer
    mv /opt/openremote/openremote_server.new /opt/openremote/openremote_server
    EXEC_CMD="/opt/openremote/openremote_server --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117"
else
    echo "[DEPLOY] g++ not found, using zero-dependency Python3 server..."
    chmod +x /opt/openremote/server/signal_relay_server.py
    EXEC_CMD="/usr/bin/python3 /opt/openremote/server/signal_relay_server.py --signal-port 21116 --stun1 21115 --stun2 21118 --relay-port 21117"
fi

cat >/etc/systemd/system/openremote-server.service <<UNIT
[Unit]
Description=OpenRemote Signaling, STUN & UDP Relay Server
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
systemctl enable openremote-server
systemctl restart openremote-server
sleep 1
systemctl --no-pager -l status openremote-server
'@

$tmpSh = Join-Path $env:TEMP "openremote_deploy.sh"
[System.IO.File]::WriteAllText($tmpSh, ($remoteScript -replace "`r`n", "`n") + "`n", (New-Object System.Text.UTF8Encoding $false))
scp -P $SshPort $tmpSh "${User}@${ServerHost}:/tmp/openremote_deploy.sh"
Remove-Item -Force $tmpSh -ErrorAction SilentlyContinue
ssh -p $SshPort "${User}@${ServerHost}" "bash /tmp/openremote_deploy.sh && rm -f /tmp/openremote_deploy.sh"
if ($LASTEXITCODE -ne 0) { throw "Remote build/deploy failed with exit code $LASTEXITCODE" }

Write-Host "=== 3/3 Done! Remember to open ports in Alibaba Cloud Security Group: ===" -ForegroundColor Green
Write-Host "  TCP 21116 (Signaling)"
Write-Host "  UDP 21115 (STUN #1)"
Write-Host "  UDP 21118 (STUN #2)"
Write-Host "  UDP 21117 (Relay)"
