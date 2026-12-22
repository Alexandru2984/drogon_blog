-- Comment likes, @mentions, blocking and notification preferences.

CREATE TABLE IF NOT EXISTS comment_likes (
    comment_id INTEGER   NOT NULL REFERENCES comments(id) ON DELETE CASCADE,
    user_id    INTEGER   NOT NULL REFERENCES users(id)    ON DELETE CASCADE,
    created_at TIMESTAMP NOT NULL DEFAULT now(),
    PRIMARY KEY (comment_id, user_id)
);
CREATE INDEX IF NOT EXISTS idx_comment_likes_user ON comment_likes (user_id);

-- Who a comment names. Resolved when the comment is written, so a reader's
-- client can link the name without looking every @word up.
CREATE TABLE IF NOT EXISTS comment_mentions (
    comment_id INTEGER NOT NULL REFERENCES comments(id) ON DELETE CASCADE,
    user_id    INTEGER NOT NULL REFERENCES users(id)    ON DELETE CASCADE,
    PRIMARY KEY (comment_id, user_id)
);
CREATE INDEX IF NOT EXISTS idx_comment_mentions_user ON comment_mentions (user_id);

CREATE TABLE IF NOT EXISTS user_blocks (
    blocker_id INTEGER   NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    blocked_id INTEGER   NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    created_at TIMESTAMP NOT NULL DEFAULT now(),
    PRIMARY KEY (blocker_id, blocked_id),
    CONSTRAINT user_blocks_not_self CHECK (blocker_id <> blocked_id)
);
CREATE INDEX IF NOT EXISTS idx_user_blocks_blocked ON user_blocks (blocked_id);

-- A row means "do not tell me about this kind". Absence is the default, so
-- existing accounts, and kinds added later, stay on without a backfill.
CREATE TABLE IF NOT EXISTS notification_mutes (
    user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    kind    TEXT    NOT NULL,
    PRIMARY KEY (user_id, kind)
);

ALTER TABLE notifications DROP CONSTRAINT IF EXISTS notifications_kind_check;
ALTER TABLE notifications ADD CONSTRAINT notifications_kind_check
    CHECK (kind IN ('comment', 'reply', 'follow', 'new_post', 'like',
                    'mention', 'comment_like'));

-- Same as 0004 plus parent_id. Without it a reply arriving over the
-- WebSocket was shown as a new top-level comment until the page reloaded.
-- Dropped and created again rather than replaced: only its owner may replace a
-- function, and on some installs that is not the role running migrations. The
-- owner of the schema may drop it.
DROP TRIGGER IF EXISTS trg_comments_notify ON comments;
DROP FUNCTION IF EXISTS notify_new_comment();
CREATE FUNCTION notify_new_comment() RETURNS TRIGGER AS $$
DECLARE
    author_row RECORD;
BEGIN
    SELECT id, username, profile_image
      INTO author_row
      FROM users
     WHERE id = NEW.user_id;

    PERFORM pg_notify('blog_event', json_build_object(
        'kind',              'comment',
        'id',                NEW.id,
        'post_id',           NEW.post_id,
        'parent_id',         NEW.parent_id,
        'content',           LEFT(NEW.content, 1000),
        'content_truncated', length(NEW.content) > 1000,
        'created_at',        NEW.created_at::text,
        'author', json_build_object(
            'id',            author_row.id,
            'username',      author_row.username,
            'profile_image', author_row.profile_image
        )
    )::text);
    RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_comments_notify
AFTER INSERT ON comments
FOR EACH ROW EXECUTE FUNCTION notify_new_comment();
