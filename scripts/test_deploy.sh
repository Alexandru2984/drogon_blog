#!/usr/bin/env bash
# Run scripts/deploy.sh against a separate checkout, server and database.
#
#   DB_HOST=127.0.0.1 DB_PORT=5432 DB_PASSWORD=... scripts/test_deploy.sh
#
# DB_* describe a PostgreSQL superuser named "postgres" on a disposable server.
# A small program stands in for the compiled blog, and shell functions for
# systemd and cmake; the migrations, database roles, Git and the deployment
# itself are real.
# shellcheck disable=SC2015,SC2016  # "a && b || fail": fail does not return
set -euo pipefail

: "${DB_HOST:?}" "${DB_PORT:?}" "${DB_PASSWORD:?}"
source_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d)
db=${TEST_DATABASE:-blog_deploy_test}
export PGPASSWORD=$DB_PASSWORD
role_key=$(openssl rand -hex 12)
admin() { psql -h "$DB_HOST" -p "$DB_PORT" -U postgres -d "${2:-$db}" -X -q -At -v ON_ERROR_STOP=1 -c "$1"; }
# shellcheck disable=SC2329  # called by the trap
cleanup() {
    if [[ -s "$work/pid" ]]; then kill "$(<"$work/pid")" 2>/dev/null || true; fi
    admin "DROP DATABASE IF EXISTS $db WITH (FORCE)" postgres
    admin "DROP ROLE IF EXISTS ${db}_owner" postgres
    admin "DROP ROLE IF EXISTS ${db}_user" postgres
    rm -rf "$work"
}
trap cleanup EXIT

port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
export BLOG_URL=http://127.0.0.1:$port HEALTH_TIMEOUT=5 DEPLOY_LOCK_WAIT=1

admin "CREATE ROLE ${db}_owner LOGIN PASSWORD '$role_key'" postgres
admin "CREATE ROLE ${db}_user LOGIN PASSWORD '$role_key'" postgres
admin "CREATE DATABASE $db OWNER ${db}_owner" postgres
env DB_NAME="$db" DB_USER="${db}_owner" DB_PASSWORD="$role_key" sh "$source_dir/migrations/apply.sh" >/dev/null 2>&1
admin "GRANT SELECT ON ALL TABLES IN SCHEMA public TO ${db}_user"

# --- stand-ins -------------------------------------------------------------
mkdir "$work/bin"
cat > "$work/bin/cmake" <<'SH'
#!/bin/sh
[ "$1" != --build ] || install -m 755 blog.py build/blog
SH
cat > "$work/bin/systemctl" <<SH
#!/usr/bin/env bash
[[ "\$1" != --no-ask-password ]] || shift
running() { [[ -s $work/pid ]] && kill -0 "\$(<$work/pid)" 2>/dev/null; }
case "\$1 \${*: -1}" in
    "start drogon-blog-migrate.service")
        echo started >> $work/migrations
        . $work/migrate.env
        exec env DB_HOST=$DB_HOST DB_PORT=$DB_PORT DB_NAME=$db DB_USER="\$user" DB_PASSWORD="\$password" \
            sh $work/app/migrations/apply.sh --deploy ;;
    "restart drogon-blog.service")
        echo restarted >> $work/restarts
        if running; then kill "\$(<$work/pid)"; while running; do sleep 0.05; done; fi
        cd $work/app
        env BLOG_PORT=$port PGPASSWORD=$role_key DSN="host=$DB_HOST port=$DB_PORT user=${db}_user dbname=$db" \
            setsid ./build/blog >> $work/blog.log 2>&1 9>&- </dev/null &
        echo \$! > $work/pid ;;
    "is-active drogon-blog.service") running ;;
    show*) printf 'MainPID=0\nInvocationID=x\nExecStart={ path=$work/app/build/blog ; }\n' ;;
    *) echo "unexpected: systemctl \$*" >&2; exit 1 ;;
esac
SH
chmod 755 "$work/bin/"*

git init -q -b main "$work/upstream"
up() { git -C "$work/upstream" -c user.name=test -c user.email=test@example.test "$@"; }
cp -r "$source_dir/migrations" "$source_dir/scripts" "$work/upstream/"
mkdir -p "$work/upstream/public/assets"
echo '<script src="/assets/app-1.js"></script>' > "$work/upstream/public/index.html"
echo 'one' > "$work/upstream/public/assets/app-1.js"
printf 'build/\n.env\nuploads\n' > "$work/upstream/.gitignore"
cat > "$work/upstream/blog.py" <<'PY'
#!/usr/bin/env python3
"""Stands in for the blog: the same addresses, and data from the same database."""
import http.server, json, os, pathlib, subprocess, sys
QUERY = 'SELECT title FROM posts LIMIT 1'
candidate = 'BLOG_PORT' not in os.environ
port = json.load(open('config.json'))['listeners'][0]['port'] if candidate else int(os.environ['BLOG_PORT'])
def query(sql):
    return subprocess.run(['psql', os.environ['DSN'], '-XAtc', sql], capture_output=True).returncode == 0
class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split('?')[0]
        file = pathlib.Path('build/live-public' + (path if path != '/' else '/index.html'))
        body = None
        if path == '/healthz': body = b'{"status": "ok"}'
        elif path == '/readyz': body = b'{}' if query('SELECT 1') else None
        elif path == '/feed.xml': body = b'<feed/>' if query(QUERY) else None
        elif path == '/posts': body = b'{}' if query(QUERY) else None
        elif file.is_file(): body = file.read_bytes()
        self.send_response(200 if body is not None else 500)
        self.send_header('Content-Type', 'text/html' if path == '/' else 'text/plain')
        self.end_headers()
        self.wfile.write(body or b'')
    def log_message(self, *args): pass
http.server.ThreadingHTTPServer(('127.0.0.1', port), Handler).serve_forever()
PY
up add -A; up commit -qm first
git clone -q "$work/upstream" "$work/app"
mkdir -p "$work/app/build/live-public" "$work/app/uploads"
install -m 755 "$work/app/blog.py" "$work/app/build/blog"
printf 'DB_HOST=%s\nDB_PORT=%s\nDB_NAME=%s\nDB_USER=%s_user\nDB_PASSWORD="%s"\nOTHER=$(touch %s/executed)\n' \
    "$DB_HOST" "$DB_PORT" "$db" "$db" "$role_key" "$work" > "$work/app/.env"
owner_role() { printf 'user=%s_owner\npassword=%s\n' "$db" "$role_key" > "$work/migrate.env"; }
owner_role

# --- helpers ---------------------------------------------------------------
fail() { echo "FAIL  $*"; tail -25 "$work/log"; exit 1; }
pass() { echo "ok    $*"; }
deploy() { code=0; PATH="$work/bin:$PATH" "$work/app/scripts/deploy.sh" > "$work/log" 2>&1 || code=$?; }
count() { if [[ -f "$work/$1" ]]; then wc -l < "$work/$1"; else echo 0; fi; }
migration() { printf '%s\n' "$2" > "$work/upstream/migrations/$1.sql"; }
commit() { up add -A; up commit -qm "$1"; rev=$(up rev-parse HEAD); }
applied() { [[ "$(admin "SELECT count(*) FROM applied_migrations WHERE id = '$1'")" == "$2" ]]; }
serving() { cmp -s "$work/app/build/blog" <(git -C "$work/app" show "$1:blog.py") && "$work/app/scripts/probe.sh" "$BLOG_URL" >/dev/null; }
result() { tail -1 "$work/log" | grep -qF "RESULT: $1"; }
deployed() {
    [[ $code == 0 ]] && result "DEPLOYED ${rev:0:12}" || fail "$1: exit code $code"
    serving "$rev" && grep -qx "revision=$rev" "$work/app/build/RELEASE" || fail "$1: another revision is running"
    live=$rev; restarts=$(count restarts); pass "$1"
}
# untouched <name> <exit code> <result>: the service still runs the old release and was not restarted.
untouched() {
    [[ $code == "$2" ]] && result "$3" || fail "$1: exit code $code"
    [[ "$(count restarts)" == "$restarts" ]] || fail "$1: the service was restarted"
    serving "$live" || fail "$1: the old release does not work"
}
undo() { up revert --no-edit HEAD >/dev/null; rev=$(up rev-parse HEAD); }

# --- cases -----------------------------------------------------------------
rev=$(up rev-parse HEAD); deploy
[[ "$(count migrations)" == 0 ]] || fail "migrations were started without need"
[[ ! -e "$work/executed" ]] || fail ".env was executed"
deployed "no migration is pending"

migration 9001_extra "ALTER TABLE posts ADD COLUMN extra TEXT; CREATE TABLE extra (id INT); GRANT SELECT ON extra TO ${db}_user;"
sed -i "s/^QUERY = .*/QUERY = 'SELECT extra FROM posts LIMIT 1'/" "$work/upstream/blog.py"
commit compatible; deploy
applied 9001_extra 1 || fail "the migration was not applied"
[[ "$(count migrations)" == 1 ]] || fail "the migration unit did not run"
grep -q "The running release works with the new schema" "$work/log" || fail "the old release was not checked"
deployed "a compatible migration is applied before the restart"

echo '# no change to the schema' >> "$work/upstream/blog.py"; commit again; deploy
[[ "$(count migrations)" == 1 ]] || fail "an applied migration ran again"
deployed "an applied migration does not run again"

migration 9002_drop 'ALTER TABLE posts DROP COLUMN extra;'; commit destructive; deploy
untouched "a destructive migration" 65 "REFUSED: migrations need a person: manual 9002_drop"
applied 9002_drop 0 && [[ "$(git -C "$work/app" rev-parse HEAD)" == "$live" ]] || fail "a destructive migration changed something"
pass "a destructive migration is refused before anything changes"
rm "$work/upstream/migrations/9002_drop.sql"

echo '-- edited' >> "$work/upstream/migrations/9001_extra.sql"; commit edited; deploy
untouched "an edited migration" 65 "REFUSED: migrations need a person: diverged 9001_extra"
pass "a migration that was edited after it was applied is refused"
git -C "$work/upstream" show "$live:migrations/9001_extra.sql" > "$work/upstream/migrations/9001_extra.sql"

migration 9003_fails 'CREATE TABLE half (id INT); CREATE TABLE posts (id INT);'; commit failing; deploy
untouched "a failing migration" 1 "FAILED before the restart"
applied 9003_fails 0 && [[ "$(admin "SELECT to_regclass('half') IS NULL")" == t ]] || fail "half of a migration stayed"
pass "a migration that fails leaves the schema and the service alone"
rm "$work/upstream/migrations/9003_fails.sql"; commit "without it"

migration 9004_role 'CREATE TABLE by_role (id INT);'; commit role
printf 'user=%s_user\npassword=%s\n' "$db" "$role_key" > "$work/migrate.env"; deploy; owner_role
untouched "a role without rights" 1 "FAILED before the restart"
applied 9004_role 0 || fail "the runtime role changed the schema"
pass "a role without the right to change the schema stops the deployment"
deploy; deployed "the same revision is deployed after the role was corrected"

DB_ENV=$(<"$work/app/.env"); sed -i 's/^DB_PASSWORD=.*/DB_PASSWORD=wrong/' "$work/app/.env"
echo '# database away' >> "$work/upstream/blog.py"; commit "database away"; deploy
printf '%s\n' "$DB_ENV" > "$work/app/.env"
untouched "a database that does not answer" 65 "REFUSED: the migrations could not be compared"
pass "a database that cannot be read stops the deployment"

migration 9005_then_crash 'ALTER TABLE posts ADD COLUMN later INT NOT NULL DEFAULT 0;'
sed -i "s/^QUERY = .*/&\nif 'BLOG_PORT' in os.environ: sys.exit('broken')/" "$work/upstream/blog.py"
commit crash; deploy
[[ $code == 1 ]] && result "FAILED, PREVIOUS RELEASE RESTORED" || fail "a crash after the migration: exit code $code"
applied 9005_then_crash 1 || fail "the additive migration was not kept"
serving "$live" || fail "the previous binary does not work with the new schema"
grep -qx "revision=$live" "$work/app/build/RELEASE" || fail "the failed revision was recorded as deployed"
pass "a release that crashes after its migration is rolled back, and the old one works with the new schema"
sed -i "/sys.exit('broken')/d" "$work/upstream/blog.py"; commit repaired; deploy; deployed "the corrected release is deployed"

echo '<script src="/assets/app-2.js"></script>' > "$work/upstream/public/index.html"; commit "a missing asset"; deploy
[[ $code == 1 ]] && result "FAILED, PREVIOUS RELEASE RESTORED" || fail "a missing asset: exit code $code"
serving "$live" || fail "a missing asset: the old page is not back"
pass "a page that names a missing asset is rolled back"
echo 'two' > "$work/upstream/public/assets/app-2.js"; commit "with the asset"; deploy; deployed "a new page is published with its asset"

sed -i "s/^QUERY = .*/QUERY = 'SELECT missing FROM posts LIMIT 1'/" "$work/upstream/blog.py"; commit "wrong query"; deploy
[[ $code == 1 ]] && result "FAILED, PREVIOUS RELEASE RESTORED" || fail "a broken query: exit code $code"
serving "$live" || fail "a broken query: the old release is not back"
pass "a release that is ready but cannot read posts is rolled back"
undo

migration 9006_slow 'CREATE TABLE slow AS SELECT 1 AS n FROM pg_sleep(2);'; commit slow
run_migrations() { env DB_NAME="$db" DB_USER="${db}_owner" DB_PASSWORD="$role_key" sh "$work/upstream/migrations/apply.sh" --deploy > "$work/log.$1" 2>&1; }
run_migrations 1 & first=$!; run_migrations 2 & second=$!
wait "$first" || fail "concurrent migrations: $(tail -2 "$work/log.1")"
wait "$second" || fail "concurrent migrations: $(tail -2 "$work/log.2")"
applied 9006_slow 1 || fail "concurrent migrations: not applied once"
pass "two concurrent runs apply a migration once"

exec 8>"$work/app/build/.deploy.lock"; flock 8
restarts=$(count restarts); deploy; flock -u 8
untouched "a second deployment" 75 "BLOCKED: another deployment"
pass "a second deployment waits, then gives up without changes"
deploy; deployed "the next deployment works"
echo "all cases passed"
