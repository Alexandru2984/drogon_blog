# Security review and redesign — 5 December 2026

Scope: working tree based on `883ca19`, including the existing uncommitted
security and interface work. Reviewed application trust boundaries and deployment
configuration; exercised an isolated application and disposable PostgreSQL 18
cluster. No production test accounts, writes, load tests, deployment or migrations.
The review covers threat model, blast radius, detection, response, regulatory
scope and vendors.

## Findings and remediation

| ID | Priority | Evidence | Resolution |
| --- | --- | --- | --- |
| DEC-01 | High availability risk | WebSocket controls allow up to 2048 bytes. A 2012-byte `{"type":` plus 1001 nested arrays causes JsonCpp to throw `Exceeded stackLimit in readValue()`. The WebSocket handler did not catch parser exceptions. HTTP's exception handler does not cover this message callback. | Limit control JSON depth to 16, catch `Json::Exception`, close only the offending connection with code 1008. Add a real browser regression that sends the 2012-byte payload and checks readiness and the authenticated HTTP session afterward. |
| DEC-02 | Low, defense in depth | The CSRF cookie/header pair was compared only with itself, although the generated token was already stored in the session. A matching pair from another session passed that check. Existing exact-Origin and host-prefixed cookie controls substantially reduce browser exploitability; this is not evidence that those controls were bypassed. | Require the token to match the resolved session. Keep the cheap cookie/header check in sync advice; check session binding in pre-routing, where Drogon actually supplies the session. Cross-session and invented-token regressions cover rejection and a legitimate update. |
| DEC-03 | Low, privacy policy consistency | An author's conditional draft read used the generic 304 helper and lost `Cache-Control: private, no-store`. Its full 200 response already prohibited storage. | Preserve no-store on draft 304 responses. Regression checks both 200 and 304 and `Vary: Cookie`. |
| DEC-04 | Moderate package advisory; SSR path not present here | The initial npm audit reported five moderate package entries associated with the same Vue I18n advisory, plus one low minimatch entry. Vue I18n's advisory concerns SSR escaping; this application renders its Vue interface in the browser. | Update Vue I18n to 11.4.25 and minimatch to 11.0.10, including declared minimum ranges and lockfile. Final frontend and E2E audits report zero known advisories. |
| DEC-05 | Medium operational risk | The Vite development proxy implicitly targeted port 8092, which is the live application on this host. Previewing a form could therefore write to production even though the E2E harness rejects that target. | Default development traffic to the disposable backend port 18092, allow an explicit `BLOG_DEV_BACKEND` override, and derive the WebSocket target from the same address. |

The parser exception was reproduced using the linked JsonCpp library without
crashing a production service. An initial CSRF implementation attempted to read
the session in sync advice and crashed the isolated application; that version
was corrected before final testing. The session check now handles missing
sessions explicitly. Only the corrected implementation is eligible for release.

## Verification

Verification uses the corrected CSRF pipeline and bounded WebSocket parser.

- Native regression suite: **121 cases, 1106 assertions passed**.
- Browser regression coverage: **37 distinct scenarios passed** across the full
  run and the final focused run (**14/14 passed**). The full run exposed two
  harness issues: a successful recovery-code response took 5.1 seconds against
  a five-second UI wait, and an unscoped heading query matched duplicate feed
  titles during navigation. The helper now allows ten seconds for deliberate
  Argon2 hashing; the Markdown regression waits for the exact article h1 and
  visible body. The final focused run includes both corrected cases, all TOTP
  cases, all six security-boundary cases and all four WebSocket cases.
- Frontend: TypeScript/build and ESLint pass; output is staged outside the live
  document root. English and Romanian, light/dark, and 320–1440 px layouts are
  checked in Chromium: **48 layout checks, zero page errors**. Preview content
  exists only in the disposable database.
- Focused cppcheck: security policy, WebSocket handler and post controller.
- Raw isolated HTTP probes: conflicting Content-Length/Transfer-Encoding and
  duplicate Content-Length return 400; traversal returns 403; `.env` and
  `config.json` return 404. Oversized numeric IDs and malformed login JSON return
  400. Private anonymous endpoints return 401 with no-store. Readiness stays 200.
- Executable CI/container source pins pass the repository checker. A narrow
  tracked-file signature scan found no private-key, GitHub-token, AWS-access-key
  or OpenAI-key signatures. This does not cover Git history or runtime secrets.

## Threat model and blast radius

| Threat | Likelihood / impact | Relevant controls and evidence |
| --- | --- | --- |
| Authenticated denial of service | Medium / high | DEC-01; bounded frames, JSON depth, control rate, subscriptions, connections and worker queues. Parser-depth regression exercises the actual WebSocket. |
| Account/session spoofing or privilege escalation | Medium / high | Argon2id, session rotation/revocation, host-prefixed secure cookies, server-side role checks, exact-Origin checks, session-bound CSRF, TOTP/passkey/recovery tests. |
| Private message or draft disclosure | Medium / high | Owner-scoped queries, published/hidden predicates, private response policy, draft regressions and two-browser message tests. |

Worst case after an application/database compromise: all accounts, email
addresses, password hashes, messages, drafts, session metadata and encrypted
TOTP seeds in that database. TOTP encryption does not protect against a process
compromise that can also read its key. User counts and financial ALE are unknown;
no customer-data export or financial-loss model was used to invent figures.

## Detection and response

Structured access/audit logs, metrics and sampled WebSocket policy-closure logs
are present. The depth defense uses the existing sampled policy counter rather
than logging hostile payloads. Alert delivery, an operator acknowledgement and
measured MTTD have not been verified. Target: operator notification within five
minutes of sustained 5xx, readiness failure or abnormal authentication/policy
rejection rates; this is a target, not a measured capability.

The existing [incident runbook](../../ops/RUNBOOK-security-incident.md) includes
containment, revocation, key rotation, evidence handling and a communication
template. A delivered alert, operator-led incident tabletop and an isolated
restore from an off-host backup remain operational work. They are not replaced
by source review or a passing test suite.

## Regulatory and vendors

The application handles account and message data. Applicable notification
obligations and timing require an assessment of the operator, jurisdiction and
actual incident. No compliance certification is claimed.

Visible dependencies on external services: Cloudflare, SMTP, optional
Sentry/analytics and optional breached-password lookup. No new vendor was added.
Account settings, subprocessors, DPAs and vendor security reviews were not
inspected. SMTP and breach lookup were disabled in the disposable test service.

## Remaining limits and verdict

The application fixes passed the local checks recorded above. Production
has not received this release. A separate service OS account remains useful
isolation beyond the existing systemd sandbox. Native-library/OS advisories need
a full deployed-image inventory; npm audit does not cover them. Rate limiting
is disabled for the browser suite, while native tests cover token-bucket bounds.
No broad network fuzzing, sanitizer campaign or destructive availability test
was run against production.

Verdict: **local remediation validated; operational checks remain**. The reviewed
release can proceed through the normal deployment process. Preserve the unverified
alert delivery, restore drill and vendor/account review as explicit work.

## Redesign

The local interface uses serif display typography, neutral light/ink surfaces
and a warm accent, with a consistent masthead, article summaries, reading view,
navigation and authentication forms. Mobile sort controls scroll horizontally
instead of consuming several rows in Romanian. Both language/theme variants
retain keyboard navigation, focus trapping and reduced-motion behavior.
Core text/accent token contrast is at least 4.57:1 in light mode and 5.48:1 in
dark mode across the four shared surfaces; this is a token calculation, not a
claim of a complete accessibility certification.

## References

- [OWASP CSRF prevention](https://cheatsheetseries.owasp.org/cheatsheets/Cross-Site_Request_Forgery_Prevention_Cheat_Sheet.html)
- [OWASP authorization](https://cheatsheetseries.owasp.org/cheatsheets/Authorization_Cheat_Sheet.html)
- [Vue I18n advisory](https://github.com/advisories/GHSA-786j-gfwp-vhm5)
- [minimatch advisory](https://github.com/advisories/GHSA-3924-r96c-gp9w)
- [Drogon security overview](https://github.com/drogonframework/drogon/security)
