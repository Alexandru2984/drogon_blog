#!/usr/bin/env bash
# Deploy the blog on the host it runs from: check, build, migrate, restart, verify.
#
# The GitHub webhook runs this as micu, without sudo, for a commit whose CI
# passed. It can also be started by hand from the checkout. DEPLOY_REVISION
# names the commit; the default is the newest commit of origin/main.
#
#   1. Compare the migrations of the new revision with the database, before
#      anything changes. A migration that is not an ordinary one (see
#      migrations/apply.sh) stops the deployment here: README.md,
#      "Migrations that need a person".
#   2. Move the checkout, build, and start the new binary on a private port.
#   3. Apply the ordinary migrations with drogon-blog-migrate.service, which
#      has its own database role. The running release must still work after it.
#   4. Restart, wait for /readyz, publish the frontend, read real pages.
#      If any of that fails, the previous binary and page come back. The
#      schema stays: ordinary migrations only add, so the old binary runs on.
#
# The last line is the result. Exit code 0: this revision is running and was
# checked. 65: refused, nothing was changed. 75: another deployment is running.
# 1: failed; the line says what is running now.
set -Eeuo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."

SERVICE=drogon-blog.service
MIGRATE=drogon-blog-migrate.service
BIN=build/blog
PREV=build/blog.prev
LIVE=build/live-public
URL=${BLOG_URL:-http://127.0.0.1:8092}
SDK=${DROGON_SDK:-/home/micu/.local/share/drogon-blog/drogon-1.9.14}
LOG=${DEPLOY_LOG:-}

if [[ -n "$LOG" ]]; then
    mkdir -p "$(dirname "$LOG")"
    exec > >(tee -a "$LOG") 2>&1
fi

log() { printf '[%s] %s\n' "$(date --iso-8601=seconds)" "$*"; }
result() { trap - EXIT; rm -rf "${scratch:-}"; log "RESULT: $2"; exit "$1"; }
unit() { systemctl --no-ask-password "$1" "$2"; }

ready() {
    local deadline=$((SECONDS + ${HEALTH_TIMEOUT:-45}))
    while (( SECONDS < deadline )); do
        systemctl is-active --quiet "$SERVICE" &&
            curl -fs --max-time 2 -o /dev/null "$URL/readyz" && return 0
        sleep 0.5
    done
    return 1
}

# Compares the migrations in a directory with the database, as the blog's own
# role: it may read the list of applied migrations and cannot change it.
check_migrations() (
    while IFS='=' read -r name value; do
        case "$name" in DB_HOST|DB_PORT|DB_NAME|DB_USER|DB_PASSWORD)
            value=${value%$'\r'}
            if [[ "$value" == \"*\" || "$value" == \'*\' ]]; then value=${value:1:-1}; fi
            export "$name=$value" ;;
        esac
    done < .env
    exec sh "$1/apply.sh" --check
)

# shellcheck disable=SC2317  # called by the trap
restore_binary() {
    # Copy, then rename: a running executable cannot be opened for writing.
    install -m 0755 "$PREV" "$BIN.rollback"
    mv -f "$BIN.rollback" "$BIN"
}

stage=prepare
# shellcheck disable=SC2317  # called by the trap
finish() {
    local code=$?
    trap - EXIT
    case "$stage" in
        prepare) result "$code" "FAILED before the build. The running release was not touched." ;;
        build)
            restore_binary || true
            result 1 "FAILED before the restart. The running release was not touched." ;;
        activate)
            log "The new release does not work. Restoring the previous one."
            restore_binary
            if [[ -f "$scratch/index.html" ]]; then
                install -m 0644 "$scratch/index.html" "$LIVE/.index-rollback"
                mv -f "$LIVE/.index-rollback" "$LIVE/index.html"
            fi
            unit restart "$SERVICE" || true
            if ready && scripts/probe.sh "$URL"; then
                result 1 "FAILED, PREVIOUS RELEASE RESTORED. ${revision:0:12} is checked out but not running."
            fi
            result 1 "FAILED, NEEDS A PERSON. The previous release does not answer: journalctl -u $SERVICE" ;;
    esac
}
trap finish EXIT

mkdir -p build
scratch=$(mktemp -d)
# Two pushes in quick succession start two deployments. The second waits.
exec 9>build/.deploy.lock
flock -w "${DEPLOY_LOCK_WAIT:-900}" 9 || result 75 "BLOCKED: another deployment is still running."

[[ -z "$(git status --porcelain --untracked-files=no)" ]] ||
    result 65 "REFUSED: tracked files have local changes."
git fetch --quiet origin main
revision=$(git rev-parse --verify --quiet "${DEPLOY_REVISION:-FETCH_HEAD}^{commit}") ||
    result 65 "REFUSED: the revision does not exist."
git merge-base --is-ancestor "$revision" FETCH_HEAD ||
    result 65 "REFUSED: ${revision:0:12} is not on origin/main."
git merge-base --is-ancestor HEAD "$revision" ||
    result 65 "REFUSED: ${revision:0:12} does not contain the checked-out revision."
log "Deploying ${revision:0:12}"

# Not tar: the webhook runs this with RestrictSUIDSGID=, which takes openat2 away from it.
mkdir "$scratch/migrations"
for file in $(git ls-tree --name-only "$revision" migrations/); do
    git show "$revision:$file" > "$scratch/$file"
done
code=0
pending=$(check_migrations "$scratch/migrations") || code=$?
case "$code" in
    0) log "No migration is pending." ;;
    3) log "Ordinary migrations to apply: ${pending//$'\n'/, }" ;;
    4) result 65 "REFUSED: migrations need a person: ${pending//$'\n'/, }. Nothing was changed. See README.md, \"Migrations that need a person\"." ;;
    *) result 65 "REFUSED: the migrations could not be compared with the database. Nothing was changed." ;;
esac

git merge --quiet --ff-only "$revision"
python3 scripts/save_running_binary.py "$BIN" "$PREV"
stage=build
# Configure first: the source lists come from the directories, and a plain
# build does not notice a new file.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DDrogon_DIR="$SDK/lib/cmake/Drogon" -DTrantor_DIR="$SDK/lib/cmake/Trantor" >/dev/null
cmake --build build --target blog -j2
python3 -B scripts/check_candidate.py "$PWD/$BIN"
if [[ "$(git rev-parse HEAD)" != "$revision" || -n "$(git status --porcelain --untracked-files=no)" ]]; then
    log "The checkout changed during the build."
    exit 1
fi

if (( code == 3 )); then
    unit start "$MIGRATE" || { log "The migrations failed: journalctl -u $MIGRATE"; exit 1; }
    check_migrations migrations || { log "Migrations are still pending."; exit 1; }
    log "Migrations applied."
    if scripts/probe.sh "$URL"; then
        log "The running release works with the new schema."
    else
        log "The running release does not work with the new schema. Continuing with the new release."
    fi
fi

stage=activate
if [[ -f "$LIVE/index.html" ]]; then cp "$LIVE/index.html" "$scratch/index.html"; fi
unit restart "$SERVICE"
ready || { log "Not ready in time."; exit 1; }
if [[ -d "$LIVE" ]]; then python3 scripts/promote-frontend.py public; fi
scripts/probe.sh "$URL"
printf 'revision=%s\nbinary_sha256=%s\ndeployed_at=%s\n' \
    "$revision" "$(sha256sum "$BIN" | cut -d' ' -f1)" "$(date --iso-8601=seconds)" > build/RELEASE.new
mv -f build/RELEASE.new build/RELEASE
result 0 "DEPLOYED ${revision:0:12}"
