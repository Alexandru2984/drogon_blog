<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { onMounted, ref } from 'vue'
import QRCode from 'qrcode'
import { twoFactorApi, webauthnRegister, type Passkey, type Status2fa }
  from '@/api/twofactor'
import { accountApi, type SessionEntry } from '@/api/account'
import { useToastStore } from '@/stores/toast'
import { formatDateTime as formatWhen, formatDateShort } from '@/lib/date'

const toasts = useToastStore()
const { t } = useI18n()

const status      = ref<Status2fa | null>(null)
const passkeys    = ref<Passkey[]>([])
const setupSecret = ref('')
const setupUrl    = ref('')
const setupQrSrc  = ref('')
const setupCode   = ref('')
const newCodes    = ref<string[]>([])
const acceptCodes = ref(false)
const passkeyNick = ref('')
const managementPw = ref('')
const disablePw   = ref('')
const disableCode = ref('')
const regenPw     = ref('')
const loading     = ref(false)
const error       = ref('')

// ---- Password + active sessions ----
const sessions      = ref<SessionEntry[]>([])
const currentPw     = ref('')
const newPw         = ref('')
const confirmPw     = ref('')
const pwBusy        = ref(false)
const sessionsBusy  = ref(false)

const pageLoading = ref(true)

// allSettled, in parallel, deliberately.
//
// Sequentially awaiting the three calls meant a failure in the first one
// (2FA status) aborted the whole function, so the page rendered with no
// status card, no passkey list AND no session list — three unrelated
// features taken out by one error, with nothing on screen to say why. It
// also cost three serial round-trips on a page that needs one.
async function refresh() {
  const [s, pk, ses] = await Promise.allSettled([
    twoFactorApi.status(),
    twoFactorApi.webauthnList(),
    accountApi.listSessions(),
  ])
  if (s.status  === 'fulfilled') status.value   = s.value
  if (pk.status === 'fulfilled') passkeys.value = pk.value.credentials
  sessions.value = ses.status === 'fulfilled' ? ses.value : []
  if (s.status === 'rejected') {
    error.value = t('sec.status_failed')
  }
  pageLoading.value = false
}
onMounted(refresh)

async function refreshSessions() {
  try {
    sessions.value = await accountApi.listSessions()
  } catch {
    // Non-fatal: the rest of the page is still useful without the list.
    sessions.value = []
  }
}

async function submitPasswordChange() {
  if (newPw.value !== confirmPw.value) {
    toasts.push(t('auth.passwords_mismatch'), 'error')
    return
  }
  pwBusy.value = true
  try {
    const r = await accountApi.changePassword(currentPw.value, newPw.value)
    currentPw.value = newPw.value = confirmPw.value = ''
    // Say how many sessions were cut: a user changing their password
    // because they suspect someone else is in the account wants to see
    // that something actually happened.
    toasts.push(
      r.revoked_sessions > 0
        ? t('sec.pw_changed_n', { n: r.revoked_sessions }, r.revoked_sessions)
        : t('sec.pw_changed'),
      'ok',
    )
    await refreshSessions()
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    pwBusy.value = false
  }
}

async function revokeOne(sid: string) {
  sessionsBusy.value = true
  try {
    await accountApi.revokeSession(sid)
    toasts.push(t('sec.signed_out'), 'ok')
    await refreshSessions()
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    sessionsBusy.value = false
  }
}

async function revokeOthers() {
  sessionsBusy.value = true
  try {
    const r = await accountApi.revokeOtherSessions()
    toasts.push(t('sec.signed_out_n', { n: r.revoked_sessions }, r.revoked_sessions), 'ok')
    await refreshSessions()
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    sessionsBusy.value = false
  }
}

// Turn a raw User-Agent into something a person can recognise. Deliberately
// crude: the goal is "is this me?", not analytics. Order matters — Edge and
// Chrome both contain "Chrome", Safari contains neither.
function describeAgent(ua: string): string {
  if (!ua) return t('sec.unknown_device')
  const browser =
    /Edg\//.test(ua)                        ? 'Edge'    :
    /OPR\/|Opera/.test(ua)                  ? 'Opera'   :
    /Firefox\//.test(ua)                    ? 'Firefox' :
    /Chrome\//.test(ua)                     ? 'Chrome'  :
    /Safari\//.test(ua)                     ? 'Safari'  :
    /curl\//.test(ua)                       ? 'curl'    : t('sec.browser')
  const os =
    /Android/.test(ua)                      ? 'Android' :
    /iPhone|iPad|iPod/.test(ua)             ? 'iOS'     :
    /Mac OS X|Macintosh/.test(ua)           ? 'macOS'   :
    /Windows/.test(ua)                      ? 'Windows' :
    /Linux/.test(ua)                        ? 'Linux'   : ''
  return os ? t('sec.agent', { browser, os }) : browser
}

async function startTotp() {
  error.value = ''
  if (!managementPw.value) {
    error.value = t('sec.confirm_first')
    return
  }
  try {
    const r = await twoFactorApi.totpSetup(managementPw.value)
    managementPw.value = ''
    setupSecret.value = r.secret
    setupUrl.value    = r.otpauth_url
    setupQrSrc.value  = await QRCode.toDataURL(r.otpauth_url, { margin: 1, width: 220 })
  } catch (e: any) {
    error.value = errorText(e, t('common.error_generic'))
  }
}

async function confirmTotp() {
  error.value = ''; loading.value = true
  try {
    const r = await twoFactorApi.totpConfirm(setupCode.value.trim())
    newCodes.value = r.recovery_codes
    setupSecret.value = ''
    setupCode.value   = ''
    await refresh()
  } catch (e: any) {
    error.value = errorText(e, t('sec.bad_code'))
  } finally { loading.value = false }
}

async function addPasskey() {
  error.value = ''; loading.value = true
  if (!managementPw.value) {
    error.value = t('sec.confirm_first')
    loading.value = false
    return
  }
  try {
    const r = await webauthnRegister(
      passkeyNick.value || 'Passkey', managementPw.value)
    passkeyNick.value = ''
    managementPw.value = ''
    if (Array.isArray(r.recovery_codes) && r.recovery_codes.length) {
      newCodes.value = r.recovery_codes
    }
    await refresh()
    toasts.push(t('sec.pk_added'), 'ok')
  } catch (e: any) {
    error.value = errorText(e, e?.message ?? t('common.error_generic'))
  } finally { loading.value = false }
}

async function removePasskey(id: number) {
  if (!managementPw.value) {
    toasts.push(t('sec.confirm_first'), 'error')
    return
  }
  if (!confirm(t('sec.pk_confirm'))) return
  try {
    await twoFactorApi.webauthnRemove(id, managementPw.value)
    managementPw.value = ''
    await refresh()
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  }
}

async function regenerateCodes() {
  error.value = ''; loading.value = true
  try {
    const r = await twoFactorApi.regenerateRecoveryCodes(regenPw.value)
    newCodes.value = r.recovery_codes
    regenPw.value = ''
    await refresh()
  } catch (e: any) {
    error.value = errorText(e, t('common.error_generic'))
  } finally { loading.value = false }
}

async function disableAll() {
  error.value = ''; loading.value = true
  try {
    await twoFactorApi.disable({ password: disablePw.value, totp_code: disableCode.value })
    disablePw.value = ''
    disableCode.value = ''
    await refresh()
    toasts.push(t('sec.disabled_done'), 'ok')
  } catch (e: any) {
    error.value = errorText(e, t('common.error_generic'))
  } finally { loading.value = false }
}

function copyCodes() {
  navigator.clipboard.writeText(newCodes.value.join('\n'))
    .then(() => toasts.push(t('sec.codes_copied'), 'ok'))
}
</script>

<template>
  <div class="security-page">
    <h1 class="page-title">{{ $t('pages.account_security') }}</h1>

    <!-- ------- Change password ------- -->
    <div class="card stack-card">
      <h2 class="card-title">{{ $t('sec.change_pw') }}</h2>
      <p class="muted">
        {{ $t('sec.change_pw_text') }}
      </p>
      <form @submit.prevent="submitPasswordChange">
        <label for="cur-pw">{{ $t('sec.current_pw') }}</label>
        <input id="cur-pw" v-model="currentPw" type="password"
               autocomplete="current-password" required />

        <label for="new-pw">{{ $t('auth.password_new') }}</label>
        <input id="new-pw" v-model="newPw" type="password" minlength="8"
               autocomplete="new-password" required />

        <label for="conf-pw">{{ $t('sec.confirm_pw') }}</label>
        <input id="conf-pw" v-model="confirmPw" type="password" minlength="8"
               autocomplete="new-password" required />

        <button type="submit" :disabled="pwBusy" style="margin-top: var(--sp-4);">
          {{ $t(pwBusy ? 'common.saving' : 'sec.change_pw') }}
        </button>
      </form>
    </div>

    <!-- ------- Active sessions ------- -->
    <div class="card stack-card">
      <h2 class="card-title">{{ $t('sec.where') }}</h2>
      <p class="muted">
        {{ $t('sec.where_text') }}
      </p>

      <div v-if="pageLoading" aria-hidden="true">
        <div v-for="n in 2" :key="n" class="session-row">
          <div style="flex: 1;">
            <div class="skeleton line short"></div>
            <div class="skeleton line medium"></div>
          </div>
        </div>
      </div>

      <p v-else-if="!sessions.length" class="muted">{{ $t('sec.no_sessions') }}</p>

      <ul v-else class="session-list">
        <li v-for="s in sessions" :key="s.sid" class="session-row">
          <div class="session-meta">
            <div class="session-agent">
              <strong>{{ describeAgent(s.user_agent) }}</strong>
              <span v-if="s.current" class="badge ok">{{ $t('sec.this_device') }}</span>
            </div>
            <div class="muted session-where">
              {{ s.ip || $t('sec.unknown_ip') }} · {{ $t('sec.last_active', { when: formatWhen(s.last_seen_at) }) }}
            </div>
          </div>
          <button v-if="!s.current" class="ghost sm" :disabled="sessionsBusy"
                  @click="revokeOne(s.sid)">
            {{ $t('sec.sign_out') }}
          </button>
        </li>
      </ul>

      <button v-if="sessions.length > 1" class="danger"
              :disabled="sessionsBusy" style="margin-top: var(--sp-4);"
              @click="revokeOthers">
        {{ $t('sec.sign_out_all') }}
      </button>
    </div>

    <h2 class="section-title">{{ $t('sec.tfa') }}</h2>
    <p class="muted">
      {{ $t('sec.tfa_text') }}
    </p>

    <div class="card stack-card identity-check">
      <h3>{{ $t('sec.identity') }}</h3>
      <p class="muted">
        {{ $t('sec.identity_text') }}
      </p>
      <label for="factor-management-pw">{{ $t('sec.pw_for_2fa') }}</label>
      <input id="factor-management-pw" v-model="managementPw" type="password"
             autocomplete="current-password" maxlength="256" />
    </div>

    <div v-if="status" class="card stack-card">
      <h3>{{ $t('sec.status') }}</h3>
      <ul>
        <li>{{ $t('auth.app') }} (TOTP): <strong>{{ $t(status.totp_enabled ? 'sec.on' : 'sec.off') }}</strong></li>
        <li>{{ $t('sec.passkeys') }}: <strong>{{ status.passkeys_count }}</strong></li>
        <li>{{ $t('sec.codes_left') }}: <strong>{{ status.recovery_codes_left }}</strong></li>
      </ul>
    </div>

    <!-- ------- New recovery codes (one-time display) ------- -->
    <div v-if="newCodes.length" class="card attention stack-card">
      <h2 class="card-title">{{ $t('sec.save_codes') }}</h2>
      <p class="muted">
        {{ $t('sec.codes_text') }}
      </p>
      <!-- Was a <pre> with a hardcoded #f8f8f8 background. The text colour
           came from the theme, so in dark mode these were near-white glyphs
           on a near-white block — the one screen on the site where being
           unreadable means losing the account. -->
      <pre class="code-block">{{ newCodes.join('\n') }}</pre>
      <div class="row tight">
        <button @click="copyCodes">{{ $t('sec.copy_codes') }}</button>
        <label class="check-inline">
          <input type="checkbox" v-model="acceptCodes" /> {{ $t('sec.saved_codes') }}
        </label>
      </div>
      <button :disabled="!acceptCodes" class="ghost" @click="newCodes = []">
        {{ $t('sec.dismiss') }}
      </button>
    </div>

    <!-- ------- TOTP setup ------- -->
    <div v-if="status && !status.totp_enabled" class="card stack-card">
      <h3>{{ $t('sec.setup_app') }}</h3>
      <p class="muted">{{ $t('sec.setup_text') }}</p>
      <button v-if="!setupSecret" :disabled="!managementPw" @click="startTotp">
        {{ $t('sec.begin') }}
      </button>
      <div v-if="setupSecret">
        <p>{{ $t('sec.scan') }}</p>
        <img v-if="setupQrSrc" :src="setupQrSrc" :alt="$t('sec.qr')"
             class="totp-qr" />
        <!-- A 32-character base32 secret has no spaces to break at, so as
             inline <code> it ran past the card on a phone. -->
        <p class="code-block totp-secret">{{ setupSecret }}</p>
        <form @submit.prevent="confirmTotp">
          <label for="totp-confirm">{{ $t('sec.enter_code') }}</label>
          <input id="totp-confirm" v-model="setupCode" inputmode="numeric"
                 autocomplete="one-time-code" pattern="[0-9]{6}" maxlength="6" required />
          <button :disabled="loading" style="margin-top: var(--sp-3);">
            {{ $t(loading ? 'auth.verifying' : 'common.confirm') }}
          </button>
        </form>
      </div>
    </div>

    <!-- ------- Passkey management ------- -->
    <div class="card stack-card">
      <h3>{{ $t('sec.passkeys') }}</h3>
      <p class="muted">{{ $t('sec.passkeys_text') }}</p>
      <!-- .inline-form wraps instead of shrinking: side by side the button
           was squeezed to a couple of characters at 320 px. -->
      <form @submit.prevent="addPasskey" class="inline-form">
        <div class="grow">
          <label for="passkey-nick">{{ $t('sec.nickname') }}</label>
          <input id="passkey-nick" v-model="passkeyNick" placeholder="MacBook Touch ID" />
        </div>
        <button :disabled="loading || !managementPw">{{ $t('sec.add_passkey') }}</button>
      </form>
      <ul v-if="passkeys.length" class="session-list" style="margin-top: var(--sp-4);">
        <li v-for="p in passkeys" :key="p.id" class="session-row">
          <div class="session-meta">
            <strong>{{ p.nickname || $t('sec.unnamed') }}</strong>
            <div class="muted">{{ $t('sec.added', { when: formatDateShort(p.created_at) }) }}</div>
          </div>
          <button :disabled="!managementPw" @click="removePasskey(p.id)"
                  class="ghost sm danger-text">{{ $t('common.remove') }}</button>
        </li>
      </ul>
    </div>

    <!-- ------- Recovery codes regen ------- -->
    <div v-if="status && (status.totp_enabled || status.passkeys_count > 0)" class="card stack-card">
      <h3>{{ $t('sec.codes') }}</h3>
      <p class="muted">{{ $t('sec.regen_text') }}</p>
      <form @submit.prevent="regenerateCodes" class="inline-form">
        <div class="grow">
          <label for="regen-pw">{{ $t('sec.current_pw') }}</label>
          <input id="regen-pw" v-model="regenPw" type="password"
                 autocomplete="current-password" required />
        </div>
        <button :disabled="loading">{{ $t('sec.regen') }}</button>
      </form>
    </div>

    <!-- ------- Disable ------- -->
    <div v-if="status && (status.totp_enabled || status.passkeys_count > 0)"
         class="card destructive stack-card">
      <h3>{{ $t('sec.disable_all') }}</h3>
      <p class="muted">
        {{ $t('sec.disable_text') }}
      </p>
      <form @submit.prevent="disableAll">
        <label for="disable-pw">{{ $t('sec.current_pw') }}</label>
        <input id="disable-pw" v-model="disablePw" type="password"
               autocomplete="current-password" required />
        <label for="disable-code">{{ $t('sec.totp_code') }}</label>
        <input id="disable-code" v-model="disableCode" inputmode="numeric"
               autocomplete="one-time-code" pattern="[0-9]{6}" maxlength="6" required />
        <button :disabled="loading" class="danger" style="margin-top: var(--sp-4);">
          {{ $t('sec.disable') }}
        </button>
      </form>
    </div>

    <p v-if="error" class="error" role="alert" style="margin-top: var(--sp-4);">{{ error }}</p>
  </div>
</template>

<style scoped>
/* Wider than the reading column: this page is a stack of settings panels,
   not prose, and the session rows need room for a device name beside a
   button. */
.security-page { max-width: 45rem; margin-inline: auto; }

.page-title { font-size: var(--step-3); margin: 0 0 var(--sp-5); }
.section-title { font-size: var(--step-2); margin: var(--sp-7) 0 var(--sp-2); }
.card-title { font-size: var(--step-1); margin: 0 0 var(--sp-2); }
.stack-card { margin-top: var(--sp-4); }
.stack-card h3 { font-size: var(--step-1); margin: 0 0 var(--sp-2); }

.session-list { list-style: none; padding: 0; margin: var(--sp-3) 0 0; }
/* Wraps rather than squeezing the device name to nothing when a long user
   agent meets a 320 px screen. */
.session-row {
  display: flex;
  flex-wrap: wrap;
  gap: var(--sp-2) var(--sp-3);
  align-items: center;
  padding: var(--sp-3) 0;
  border-top: 1px solid var(--border);
}
.session-meta { flex: 1 1 12rem; min-width: 0; }
.session-agent { display: flex; flex-wrap: wrap; gap: var(--sp-2); align-items: center; }
.session-where { overflow-wrap: anywhere; }

.check-inline {
  display: flex;
  align-items: center;
  gap: var(--sp-2);
  margin: 0;
  font-size: var(--step--1);
  /* The global `label` rule is block + margin-top, which pushed the
     checkbox onto its own line and off the button's baseline. */
}

.danger-text { color: var(--danger); }
.danger-text:hover { background: var(--danger-soft); color: var(--danger); }

.totp-qr {
  display: block;
  width: 220px;
  max-width: 100%;
  height: auto;
  /* The QR is generated as a data: URI with a white quiet zone. On a dark
     background it needs its own light padding or the outer modules bleed
     into the card and scanners lose the finder patterns. */
  background: #fff;
  padding: var(--sp-2);
  border-radius: var(--radius-sm);
  margin: var(--sp-3) 0;
}
.totp-secret { overflow-wrap: anywhere; }
</style>
