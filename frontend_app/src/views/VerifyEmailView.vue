<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { ref, onMounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { authApi } from '@/api/auth'
import { useAuthStore } from '@/stores/auth'

const route = useRoute()
const router = useRouter()
const auth = useAuthStore()
const { t } = useI18n()
const state = ref<'pending' | 'ok' | 'error'>('pending')
const message = ref(t('auth.verifying'))

onMounted(async () => {
  const token = String(route.query.token ?? '')
  if (!token) {
    state.value = 'error'
    message.value = t('auth.verify_missing')
    return
  }
  // Scrub single-use token from URL bar / browser history immediately.
  if (route.query.token) {
    router.replace({ name: 'verify', query: {} }).catch(() => {})
  }
  try {
    await authApi.verifyEmail(token)
    state.value = 'ok'
    message.value = t('auth.verified')
    if (auth.isAuthed) auth.patchUser({ email_verified: true })
  } catch (e: any) {
    state.value = 'error'
    message.value = errorText(e, t('auth.verify_failed'))
  }
})
</script>

<template>
  <div class="card auth-card wide" style="text-align: center;">
    <h1 class="auth-title">{{ $t('pages.verify_email') }}</h1>
    <p :class="state === 'ok' ? 'ok' : state === 'error' ? 'error' : 'muted'"
       :role="state === 'error' ? 'alert' : 'status'">
      {{ message }}
    </p>
    <nav class="auth-links">
      <router-link v-if="state === 'ok' && auth.isAuthed && auth.user"
                   :to="`/profile/${auth.user.id}`" class="btn">{{ $t('auth.back_profile') }}</router-link>
      <router-link v-else-if="state === 'ok'" to="/login" class="btn">{{ $t('auth.continue_login') }}</router-link>
      <router-link v-else-if="state === 'error'" to="/">{{ $t('common.back_to_feed') }}</router-link>
    </nav>
  </div>
</template>

<style scoped>
.verify-mark { font-size: var(--step-4); line-height: 1; margin: var(--sp-4) 0 var(--sp-3); }
</style>
