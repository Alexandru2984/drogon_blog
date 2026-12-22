-- What was reported, as it read when the report was filed.
--
-- A report used to hold only the target's id, so the author could edit or
-- delete the text before a moderator looked, and the queue then pointed at
-- something harmless or at nothing.
--
-- target_user_id is the author of the reported item. It gives the moderator
-- a name to act on after the item is gone, and lets account erasure find and
-- blank the copies of that person's words.
ALTER TABLE reports
    ADD COLUMN IF NOT EXISTS snapshot       TEXT    NOT NULL DEFAULT '',
    ADD COLUMN IF NOT EXISTS target_user_id INTEGER REFERENCES users(id) ON DELETE SET NULL;
