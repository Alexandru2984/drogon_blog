<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { socialApi, type NotificationKind, type NotificationPrefs } from '@/api/social'
import { useToastStore } from '@/stores/toast'

const { t } = useI18n()
const toasts = useToastStore()
const kinds: NotificationKind[] =
  ['reply', 'mention', 'comment', 'like', 'comment_like', 'follow', 'new_post']
const prefs = ref<NotificationPrefs | null>(null)
const busy = ref(false)

// Loaded when the panel is first opened; most visits only read the list.
async function load(e: Event) {
  if (!(e.target as HTMLDetailsElement).open || prefs.value) return
  try { prefs.value = await socialApi.notificationPrefs() }
  catch { toasts.push(t('common.error_generic'), 'error') }
}

async function toggle(kind: NotificationKind, input: HTMLInputElement) {
  busy.value = true
  try {
    prefs.value = await socialApi.saveNotificationPrefs({ [kind]: input.checked })
  } catch {
    input.checked = !input.checked
    toasts.push(t('notifications.settings_error'), 'error')
  } finally {
    busy.value = false
  }
}
</script>

<template>
  <details class="card notif-settings" @toggle="load">
    <summary>{{ $t('notifications.settings') }}</summary>
    <div v-if="prefs" class="notif-options">
      <label v-for="k in kinds" :key="k">
        <input type="checkbox" :checked="prefs[k]" :disabled="busy"
               @change="toggle(k, $event.target as HTMLInputElement)">
        {{ $t(`notifications.pref_${k}`) }}
      </label>
    </div>
    <p v-else class="muted">{{ $t('common.loading') }}</p>
  </details>
</template>

<style scoped>
.notif-settings { margin-bottom: var(--sp-5); }
.notif-settings summary { cursor: pointer; font-weight: 600; }
.notif-options { display: grid; grid-template-columns: repeat(auto-fit, minmax(15rem, 1fr)); gap: .25rem 1rem; margin-top: var(--sp-3); }
.notif-options label { display: flex; align-items: center; gap: .6rem; min-height: 2.75rem; margin: 0; }
.notif-options input { width: auto; margin: 0; }
</style>
