-- Earlier versions of a post, daily view totals, and a profile link.

CREATE TABLE IF NOT EXISTS post_revisions (
    id         BIGINT    GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    post_id    INTEGER   NOT NULL REFERENCES posts(id) ON DELETE CASCADE,
    title      TEXT      NOT NULL,
    content    TEXT      NOT NULL,
    created_at TIMESTAMP NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS idx_post_revisions_post ON post_revisions (post_id, id DESC);

-- post_views identifies readers (hashed) and is pruned after a week. These
-- totals identify nobody, so they can be kept and charted.
CREATE TABLE IF NOT EXISTS post_daily_views (
    post_id INTEGER NOT NULL REFERENCES posts(id) ON DELETE CASCADE,
    day     DATE    NOT NULL DEFAULT CURRENT_DATE,
    views   INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (post_id, day)
);

ALTER TABLE users ADD COLUMN IF NOT EXISTS website TEXT;
