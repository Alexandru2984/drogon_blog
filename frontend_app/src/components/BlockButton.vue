<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { socialApi } from '@/api/social'
import { useToastStore } from '@/stores/toast'

const props = defineProps<{ userId: number; username: string; blocked: boolean }>()
const emit = defineEmits<{ (e: 'changed', blocked: boolean): void }>()

const { t } = useI18n()
const toasts = useToastStore()
const on = ref(props.blocked)
const busy = ref(false)
watch(() => props.blocked, v => (on.value = v))

async function toggle() {
  if (!on.value && !confirm(t('block.confirm', { name: props.username }))) return
  busy.value = true
  try {
    await socialApi.setBlocked(props.userId, !on.value)
    on.value = !on.value
    toasts.push(t(on.value ? 'block.done' : 'block.undone', { name: props.username }), 'ok')
    emit('changed', on.value)
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    busy.value = false
  }
}
</script>

<template>
  <button type="button" class="quiet sm" :disabled="busy" @click="toggle">
    {{ $t(on ? 'block.unblock' : 'block.block') }}
  </button>
</template>
