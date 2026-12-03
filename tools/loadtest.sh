#!/usr/bin/env bash
# Starts a server, runs the load generator against it in each of its modes, and
# fails if any run loses, reorders or misdelivers a message, or if the server
# dies. Built with ThreadSanitizer, the server stops at the first data race.
#
# usage: bash tools/loadtest.sh SERVER LOADGEN [PORT]

set -u

SERVER=${1:?usage: loadtest.sh SERVER LOADGEN [PORT]}
LOADGEN=${2:?usage: loadtest.sh SERVER LOADGEN [PORT]}
PORT=${3:-9555}

# a race report stops the server at once, so the next check sees it gone
export TSAN_OPTIONS="halt_on_error=1 exitcode=66"

LOG=$(mktemp)
"$SERVER" "$PORT" > "$LOG" 2>&1 &
SERVER_PID=$!
trap 'kill "$SERVER_PID" 2>/dev/null; rm -f "$LOG"' EXIT

serverDied()
{
    echo "FAIL  the server died ($1). Its output:"
    cat "$LOG"
    exit 1
}

# wait up to 5 seconds for the server to accept connections (a TSan build starts slowly)
ready=0
for _ in $(seq 50); do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        serverDied "while starting"
    fi
    if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then
        ready=1
        break
    fi
    sleep 0.1
done
if [ "$ready" -ne 1 ]; then
    echo "FAIL  the server never accepted connections on port $PORT"
    exit 1
fi

failed=0

# run NAME LOADGEN-OPTIONS...: one loadgen run; its exit code is 0 only for an OK verdict
run()
{
    local name=$1
    shift
    local out status
    out=$("$LOADGEN" --port "$PORT" "$@" 2>&1)
    status=$?

    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        echo "$out"
        serverDied "during $name"
    fi
    if [ "$status" -ne 0 ]; then
        echo "FAIL  $name (loadgen $*)"
        echo "$out"
        failed=1
    else
        echo "OK    $name"
        echo "$out" | grep '^summary'
    fi
}

run "steady"  --pairs 10 --messages 2000                 # many pairs at full speed
run "fan-in"  --pairs 4 --fanin 8 --messages 1000        # 8 server threads writing to each receiver's socket
run "churn"   --pairs 4 --messages 2000 --churn 4        # receivers logging out and back in throughout
run "stalled" --pairs 4 --messages 2000 --stalled 2      # receivers that never read must not hold up the rest
run "paced"   --pairs 5 --messages 300 --rate 200        # a steady rate, so lateness shows up

exit "$failed"