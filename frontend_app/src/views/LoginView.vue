<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { ref } from 'vue'
import { useRouter, useRoute } from 'vue-router'
import { useAuthStore } from '@/stores/auth'
import { useToastStore } from '@/stores/toast'

const username = ref('')
const password = ref('')
const loading = ref(false)
const error = ref('')

const auth = useAuthStore()
const router = useRouter()
const route = useRoute()
const toasts = useToastStore()
const { t } = useI18n()

// Reject anything that could navigate off the current origin. Protocol-relative
// URLs (`//evil.example`) and absolute URLs both fall through to '/'.
function safeNext(raw: unknown): string {
  if (typeof raw !== 'string' || raw.length === 0) return '/'
  if (raw[0] !== '/' || raw.startsWith('//') || raw.startsWith('/\\')) return '/'
  return raw
}

async function submit() {
  error.value = ''
  loading.value = true
  try {
    const outcome = await auth.login(username.value, password.value)
    if (outcome === 'pending_2fa') {
      // The backend gated us on a second factor — hop to the verification
      // view, preserving the original `next` redirect.
      const next = safeNext(route.query.next)
      router.push({ path: '/login/2fa', query: { next } })
      return
    }
    toasts.push(t('auth.welcome', { name: auth.user!.username }), 'ok')
    router.push(safeNext(route.query.next))
  } catch (e: any) {
    error.value = errorText(e, t('auth.login_failed'))
  } finally {
    loading.value = false
  }
}
</script>

<template>
  <div class="card auth-card">
    <p class="section-label">{{ $t('journal.brand_caption') }}</p>
    <h1 class="auth-title">{{ $t('auth.login_heading') }}</h1>
    <p class="auth-note">{{ $t('journal.auth_note') }}</p>
    <form @submit.prevent="submit">
      <label for="login-username">{{ $t('auth.username') }}</label>
      <input id="login-username" v-model="username" autofocus autocomplete="username" required />
      <label for="login-password">{{ $t('auth.password_label') }}</label>
      <input id="login-password" v-model="password" type="password" autocomplete="current-password" required />
      <p v-if="error" class="error" role="alert" style="margin-top: var(--sp-3);">{{ error }}</p>
      <button :disabled="loading" style="margin-top: var(--sp-4); width: 100%;">
        {{ loading ? $t('common.loading') : $t('auth.sign_in') }}
      </button>
    </form>
    <nav class="auth-links">
      <router-link to="/forgot-password">{{ $t('auth.forgot_link') }}</router-link>
      <router-link to="/register">{{ $t('auth.register_heading') }}</router-link>
    </nav>
  </div>
</template>
