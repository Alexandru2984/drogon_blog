# Security review and community features — 22 December 2026

Scope: the whole repository starting from `84db327`, including the parts
earlier reviews had left out (WebAuthn, TOTP, two-factor sessions, mail,
database listener, moderation). Work was exercised on an isolated instance and
a disposable PostgreSQL 18 database. The live database was only read, for
counts, migration level and compatibility. This is a source review with
regression tests, not a penetration test.

## Fixed

| ID | Severity | Finding | Fix |
| --- | --- | --- | --- |
| D22-01 | High | The per-account login throttle answered `429` to a correct password and `401` to a wrong one while it was engaged, so it confirmed the very guesses it was meant to stop. | The password is not compared while the throttle is on. A successful reset by mail lifts it. (`24ed60f`) |
| D22-02 | Medium | Usernames and emails were unique byte for byte: `Ana` and `ana` could be two people, which allows impersonation. A predictable erased-account name could be registered in advance to make somebody else's erasure fail. | Unique indexes on `lower(...)`, case-insensitive lookups, random suffix on erased accounts. (`83116d5`, migration 0018) |
| D22-03 | Medium | IPv6 rate limits counted single addresses. One customer usually holds a /64, that is 2^64 of them. | Limits are counted per /64. (`5685d3c`) |
| D22-04 | Medium | Feeds, the sitemap and most writes by signed-in accounts had no limit. | Limits on each, plus one shared budget for all writes of an account. (`0aa822e`) |
| D22-05 | Medium | Reset and verification links were mailed to the address typed in the form, matched with `lower()`. PostgreSQL also folds some non-ASCII letters onto ASCII ones: `lower(U+212A)` is `k`. Two different mailboxes could match, and the link went to the one the requester chose. Exploiting it needs a mailbox with such a character, which few providers allow. | Mail goes to the stored address only. (`aff7644`) |
| D22-06 | Low | The same endpoints did database work before answering, only when the account existed, so timing showed which addresses are registered. | The answer is sent before the lookup. (`aff7644`) |
| D22-07 | Low | Reporting an unpublished draft or a hidden item answered `201` and an unused id `404`, which showed which private ids exist. | Only public items can be reported; the rest answer the same `404`. (`f4c1f7d`) |
| D22-08 | Low | Reports held only an id. The author could edit or delete the text before a moderator saw it. | The report keeps a copy and the author's name; erasure blanks the copy. (`f4c1f7d`, migration 0022) |
| D22-09 | Low, privacy | Old and new addresses stayed in the audit trail after erasure, and every mail wrote the recipient's address to the log. | Erasure removes them from the audit trail; logs show only the domain. (`f4c1f7d`, `a8bf269`) |
| D22-10 | Low | Text PostgreSQL cannot store (NUL, invalid UTF-8) reached the database and answered `500`; long text was cut in the middle of a character. | Refused at the edge with `400`; cut between characters. (`1c051b5`) |
| D22-11 | Low | Saving a post, its tags and its published state were separate statements. A failure in between left a post without tags or published without its notifications. | One transaction. (`8fcd9b7`) |
| D22-12 | Low | Control characters in a title made the Atom feed invalid XML for every subscriber. View counting used a guessable salt. | Characters removed; random salt. (`ed14cce`) |
| D22-13 | Low, abuse | Links in member posts carried no `rel` on the public pages, which makes a blog worth spamming. | `rel="nofollow ugc"` on links that leave the site. (`035f53b`) |

Functional defects found on the way and fixed: diacritics dropped from tag
addresses ("știri" became `tiri`), C, C++ and C# sharing one tag, search that
missed words typed without diacritics, Back losing the place in the feed, and
a translation error that blanked the article page.

## Optional control added

`BLOG_REQUIRE_VERIFIED_EMAIL=1` lets only accounts with a confirmed address
write posts, comments and messages. It is off by default because it needs
working outbound mail. Recommended for production; two of the seven current
accounts are unconfirmed and would have to confirm first.

## Reviewed without findings

WebAuthn (challenge used once, origin, RP id and user presence checked,
signature counter enforced in SQL, bounded CBOR), TOTP (constant-time compare,
replay refused by step), recovery codes (single use enforced in SQL),
two-factor session expiry, role checks, database listener, image processing.

## Still open

- **Audit log retention.** Entries, with IP addresses, are kept without limit.
  How long to keep them is the operator's decision.
- **Pictures of an erased account** leave with the daily cleanup job, after its
  grace period, not at the moment of erasure.
- **Private messages cannot be reported** one by one; a reader can report or
  block the person.
- **Sessions and rate limits live in one process.** Unchanged; see `SECURITY.md`.
- **Alert delivery and an off-host restore** have still not been exercised.

## Upgrade notes

Migrations 0018–0023 must be applied before the new binary starts, and the
deploy script does not do it. 0018 fails, changing nothing, if two accounts
differ only by letter case. 0023 creates the trusted `unaccent` extension and
rewrites `posts` under a lock, which is instant at the current size.

On the live database the trigger functions belong to `postgres`, not to the
application role, so 0019 recreates its function instead of replacing it. This
showed up only on the live run: the first attempt stopped there and rolled back.
A rehearsal has to keep the owners, not just the schema and the data.

Listings changed: they send `excerpt` and counters, no longer `content` and
`content_html`. The bundled interface is adapted; other API clients should read
articles from `GET /posts/{id}`.

## Verification

| Check | Result |
| --- | --- |
| Native suite, production toolchain, PostgreSQL 18.6 | 154 of 154 passed |
| Native suite in the CI image (g++ 11.4, libvips 8.12.1), PostgreSQL 17 | 154 of 154 passed, 1495 assertions |
| Native suite with AddressSanitizer and UBSan | 154 of 154 passed, no reports |
| Browser suite (Playwright, Chromium) | 40 scenarios. 38 passed in the full run; two TOTP tests hit the 30 s test limit while the host was overloaded and passed when run again on their own |
| Rate limits, from outside, switched on | feeds, search, sign-in, reset and account writes refuse at the documented count with `Retry-After` |
| Pending migrations on a copy of the live schema | applied; the result is identical to a fresh install |
| Backup and restore of the test database | content, migrations and search intact |
| clang-tidy, cppcheck, ESLint, `vue-tsc`, Storybook build, translation keys, OpenAPI routes | clean, after fixing the two style findings they raised in new code; the older cppcheck 2.7 in CI also needed two `string_view` false positives marked |
| gitleaks on the new commits, `npm audit` | no leaks, no known vulnerabilities |
| CI throughput gates, measured with `ab` | 938 req/s on `/posts`, 990 on an article, 1719 on search; the gates are 500, 500 and 200 |

Not run here: the Helm, Trivy and Docker image jobs, k6 itself, Safari and
Firefox, real mail delivery, and load on the public address.
