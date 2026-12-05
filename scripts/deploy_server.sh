#!/usr/bin/env bash
set -euo pipefail

REMOTE_HOST="${REMOTE_HOST:-nas}"
REMOTE_DIR="${REMOTE_DIR:-/home/exia/m5voice}"
REMOTE_PORT="${REMOTE_PORT:-18080}"
HEALTH_HOST="${HEALTH_HOST:-192.168.50.4}"

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

cd "$ROOT_DIR"

echo "==> Local syntax check"
python3 -m compileall -q server/app

echo "==> Sync project to ${REMOTE_HOST}:${REMOTE_DIR}"
tar \
  --exclude='.git' \
  --exclude='.pio' \
  --exclude='.venv' \
  --exclude='.uv-cache' \
  --exclude='.venv-win' \
  --exclude='__pycache__' \
  --exclude='*.pyc' \
  -czf - . | ssh "$REMOTE_HOST" "mkdir -p '$REMOTE_DIR' && tar -xzf - -C '$REMOTE_DIR'"

echo "==> Remote syntax check"
ssh "$REMOTE_HOST" "cd '$REMOTE_DIR/server' && .venv/bin/python -m compileall -q app"

echo "==> Restart remote uvicorn on port ${REMOTE_PORT}"
ssh "$REMOTE_HOST" "set -e
pid=\$(ss -ltnp 2>/dev/null | sed -n 's/.*:${REMOTE_PORT} .*pid=\\([0-9][0-9]*\\).*/\\1/p' | head -n 1)
if [ -n \"\$pid\" ]; then
  kill \"\$pid\"
  sleep 1
fi
cd '$REMOTE_DIR/server'
nohup .venv/bin/uvicorn app.main:app --host 0.0.0.0 --port '${REMOTE_PORT}' > '$REMOTE_DIR/server/uvicorn.log' 2>&1 &
echo \$! > '$REMOTE_DIR/server/uvicorn.pid'
"

echo "==> Health check"
for _ in {1..20}; do
  if curl --noproxy '*' -fsS "http://${HEALTH_HOST}:${REMOTE_PORT}/health" >/dev/null; then
    echo "OK: http://${HEALTH_HOST}:${REMOTE_PORT}/health"
    exit 0
  fi
  sleep 0.5
done

echo "Health check failed. Last remote log lines:" >&2
ssh "$REMOTE_HOST" "tail -80 '$REMOTE_DIR/server/uvicorn.log' 2>/dev/null || true" >&2
exit 1
