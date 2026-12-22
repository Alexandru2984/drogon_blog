<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import BlockedUsers from '@/components/BlockedUsers.vue'
import { ref, computed } from 'vue'
import { useRouter } from 'vue-router'
import { accountApi } from '@/api/account'
import { useAuthStore } from '@/stores/auth'
import { useToastStore } from '@/stores/toast'
import { useMessagesStore } from '@/stores/messages'

// The two things a person is entitled to do with an account holding their
// data: take a copy of it, and end it. Both are on one page, deliberately —
// "download everything first" is the advice anyone would give before the
// second one, and it is worth putting the two next to each other.

const auth     = useAuthStore()
const router   = useRouter()
const toasts   = useToastStore()
const messages = useMessagesStore()
const { t } = useI18n()

const username = computed(() => auth.user?.username ?? '')

// ---- Export -------------------------------------------------------------

const exportPw    = ref('')
const exportBusy  = ref(false)
const exportError = ref('')

async function doExport() {
  if (!exportPw.value || exportBusy.value) return
  exportBusy.value = true
  exportError.value = ''
  try {
    const { blob, filename } = await accountApi.exportData(exportPw.value)
    // Object URL rather than a data: URL — a data URL of a multi-megabyte
    // export hits the URL-length ceiling in several browsers, and the CSP
    // would have to allow data: in a place it currently does not.
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = filename
    document.body.appendChild(a)
    a.click()
    a.remove()
    // Revoked on the next frame, not immediately: Safari has not started
    // reading the blob by the time click() returns.
    requestAnimationFrame(() => URL.revokeObjectURL(url))
    exportPw.value = ''
    toasts.push(t('data.exported'), 'ok')
  } catch (e: any) {
    exportError.value = errorText(e, t('common.error_generic'))
  } finally {
    exportBusy.value = false
  }
}

// ---- Deletion -----------------------------------------------------------

const deletePw      = ref('')
const deleteConfirm = ref('')
const deleteBusy    = ref(false)
const deleteError   = ref('')
const deleteArmed   = ref(false)

// Both fields, and the typed name has to match exactly. The password is the
// security control; the typed username is what stops the button being
// pressed by someone who was reading something else.
const canDelete = computed(() =>
  !!deletePw.value && deleteConfirm.value === username.value && !deleteBusy.value)

async function doDelete() {
  if (!canDelete.value) return
  deleteBusy.value = true
  deleteError.value = ''
  try {
    await accountApi.deleteAccount(deletePw.value, deleteConfirm.value)
    // The server has already revoked every session, so the socket is
    // talking to something that no longer authorises it.
    messages.disconnectSocket()
    messages.clear()
    auth.clearSession()
    toasts.push(t('data.deleted'), 'ok')
    router.push({ name: 'home' })
  } catch (e: any) {
    deleteError.value = errorText(e, t('common.error_generic'))
  } finally {
    deleteBusy.value = false
  }
}
</script>

<template>
  <h1 class="page-title">{{ $t('nav.your_data') }}</h1>

  <section class="card" aria-labelledby="export-heading">
    <h2 id="export-heading" class="section-title">{{ $t('data.copy_title') }}</h2>
    <p class="muted section-lead">
      {{ $t('data.copy_text') }}
    </p>

    <form @submit.prevent="doExport">
      <label for="export-password">{{ $t('data.confirm_pw') }}</label>
      <input
        id="export-password"
        v-model="exportPw"
        type="password"
        autocomplete="current-password"
        aria-describedby="export-password-hint"
      />
      <p id="export-password-hint" class="muted" style="margin-top: var(--sp-2);">
        {{ $t('data.why_pw') }}
      </p>

      <p v-if="exportError" class="error" role="alert" style="margin-top: var(--sp-3);">
        {{ exportError }}
      </p>

      <div class="row tight" style="margin-top: var(--sp-4);">
        <button :disabled="!exportPw || exportBusy">
          {{ $t(exportBusy ? 'data.preparing' : 'data.download') }}
        </button>
      </div>
    </form>
  </section>

  <BlockedUsers />

  <section class="card destructive" aria-labelledby="delete-heading">
    <h2 id="delete-heading" class="section-title">{{ $t('data.delete_title') }}</h2>
    <p class="section-lead">
      {{ $t('data.delete_text') }}
    </p>
    <p class="muted section-lead">
      {{ $t('data.delete_exception') }}
    </p>
    <p class="muted section-lead">
      <strong>{{ $t('data.no_undo') }}</strong> {{ $t('data.copy_first') }}
    </p>

    <!-- The form is behind a deliberate step. A password field and a
         Delete button sitting in the open, one tab away from everything
         else on the page, is a mis-click waiting to happen. -->
    <div v-if="!deleteArmed" class="row tight">
      <button type="button" class="ghost danger-text" @click="deleteArmed = true">
        {{ $t('data.arm') }}
      </button>
    </div>

    <form v-else @submit.prevent="doDelete">
      <label for="delete-password">{{ $t('data.your_pw') }}</label>
      <input
        id="delete-password"
        v-model="deletePw"
        type="password"
        autocomplete="current-password"
      />

      <label for="delete-confirm">
        <i18n-t keypath="data.type_name" tag="span"><template #name><code>{{ username }}</code></template></i18n-t>
      </label>
      <input
        id="delete-confirm"
        v-model="deleteConfirm"
        autocomplete="off"
        spellcheck="false"
        :aria-invalid="!!deleteConfirm && deleteConfirm !== username"
      />

      <p v-if="deleteError" class="error" role="alert" style="margin-top: var(--sp-3);">
        {{ deleteError }}
      </p>

      <div class="row tight" style="margin-top: var(--sp-4);">
        <button class="danger" :disabled="!canDelete">
          {{ $t(deleteBusy ? 'data.deleting' : 'data.delete_go') }}
        </button>
        <button type="button" class="quiet" :disabled="deleteBusy"
                @click="deleteArmed = false; deletePw = ''; deleteConfirm = ''">
          {{ $t('common.cancel') }}
        </button>
      </div>
    </form>
  </section>
</template>

<style scoped>
.section-title {
  font-size: var(--step-1);
  margin: 0 0 var(--sp-2);
}
.section-lead { margin: 0 0 var(--sp-4); }

.card + .card { margin-top: var(--sp-5); }

/* The username the reader has to copy, set apart from the sentence around
   it so a trailing space or a capital is visible. */
code {
  background: var(--bg-inset);
  padding: 0.1em 0.4em;
  border-radius: var(--radius-sm);
  font-family: var(--font-mono);
  font-size: 0.92em;
}
</style>
