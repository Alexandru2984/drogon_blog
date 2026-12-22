<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { ref, onMounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { authApi } from '@/api/auth'
import { useToastStore } from '@/stores/toast'

const route = useRoute()
const router = useRouter()
const toasts = useToastStore()
const { t } = useI18n()

const token = ref(String(route.query.token ?? ''))
const password = ref('')
const confirm = ref('')
const loading = ref(false)
const error = ref('')

onMounted(() => {
  if (!token.value) {
    error.value = t('auth.reset_missing')
    return
  }
  // Scrub token from the address bar while keeping /#/reset-password intact.
  if (route.query.token) {
    router.replace({ name: 'reset', query: {} }).catch(() => {})
  }
})

async function submit() {
  if (password.value !== confirm.value) { error.value = t('auth.passwords_mismatch'); return }
  loading.value = true
  error.value = ''
  try {
    await authApi.resetPassword(token.value, password.value)
    toasts.push(t('auth.reset_done'), 'ok')
    router.push({ name: 'login' })
  } catch (e: any) {
    error.value = errorText(e, t('auth.reset_failed'))
  } finally {
    loading.value = false
  }
}
</script>

<template>
  <div class="card auth-card">
    <h1 class="auth-title">{{ $t('pages.reset_password') }}</h1>
    <form @submit.prevent="submit">
      <label for="reset-pw">{{ $t('auth.password_new') }}</label>
      <input id="reset-pw" v-model="password" type="password" required minlength="8"
             autocomplete="new-password" aria-describedby="reset-pw-hint" />
      <p id="reset-pw-hint" class="muted" style="margin-top: var(--sp-2);">
        {{ $t('auth.password_hint') }}
      </p>
      <label for="reset-pw-confirm">{{ $t('auth.password_confirm') }}</label>
      <input id="reset-pw-confirm" v-model="confirm" type="password" required minlength="8"
             autocomplete="new-password" />
      <p v-if="error" class="error" role="alert" style="margin-top: var(--sp-3);">{{ error }}</p>
      <button :disabled="loading || !token" style="margin-top: var(--sp-4); width: 100%;">
        {{ $t(loading ? 'common.saving' : 'auth.update_password') }}
      </button>
    </form>
    <nav class="auth-links">
      <router-link to="/login">{{ $t('auth.back_login') }}</router-link>
    </nav>
  </div>
</template>
