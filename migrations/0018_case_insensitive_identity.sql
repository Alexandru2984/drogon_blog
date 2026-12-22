-- One person, one name, whatever the capitalisation.
--
-- users.username and users.email were UNIQUE byte for byte, so "Ana" and
-- "ana" were two accounts. That makes impersonation trivial, and it also
-- means a phone keyboard capitalising the first letter fails a sign-in, or
-- silently sends no password-reset mail.
--
-- The indexes both enforce the rule and serve the lower(...) lookups the
-- application now makes. If a deployment already holds two accounts that
-- differ only by case, this fails and changes nothing: rename one of them
-- first. This query lists them:
--
--   SELECT lower(username), array_agg(id) FROM users
--    GROUP BY 1 HAVING count(*) > 1;

CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_ci ON users (lower(username));
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_ci    ON users (lower(email));
