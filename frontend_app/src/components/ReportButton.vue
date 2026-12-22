<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
import AppIcon from '@/components/AppIcon.vue'
import { moderationApi, type ReportReason, type ReportTargetType } from '@/api/moderation'
import { useToastStore } from '@/stores/toast'

const props = defineProps<{ targetType: ReportTargetType; targetId: number }>()

const toasts = useToastStore()
const { t } = useI18n()

const open    = ref(false)
const sent    = ref(false)
const busy    = ref(false)
const reason  = ref<ReportReason>('spam')
const detail  = ref('')

const reasons: ReportReason[] = ['spam', 'harassment', 'illegal', 'sexual', 'other']

function start() {
  open.value = true
  sent.value = false
  reason.value = 'spam'
  detail.value = ''
}

async function submit() {
  if (busy.value) return
  busy.value = true
  try {
    await moderationApi.createReport({
      target_type: props.targetType,
      target_id: props.targetId,
      reason: reason.value,
      detail: detail.value.trim() || undefined,
    })
    sent.value = true
  } catch (e: any) {
    toasts.push(errorText(e, t('report.failed')), 'error')
  } finally {
    busy.value = false
  }
}
</script>

<template>
  <div class="report" :class="{ open }">
    <button v-if="!open" class="quiet sm" @click="start">
      <AppIcon name="flag" /> {{ $t('report.open') }}
    </button>

    <div v-else class="card report-form">
      <template v-if="sent">
        <p class="muted">{{ $t('report.thanks') }}</p>
        <button class="quiet sm" @click="open = false">{{ $t('common.close') }}</button>
      </template>
      <template v-else>
        <p class="report-heading">
          {{ $t(`report.title_${targetType}`) }}
        </p>
        <label class="visually-hidden" :for="`report-reason-${targetType}-${targetId}`">{{ $t('report.reason') }}</label>
        <select :id="`report-reason-${targetType}-${targetId}`" v-model="reason">
          <option v-for="r in reasons" :key="r" :value="r">{{ $t(`report.${r}`) }}</option>
        </select>
        <label class="visually-hidden" :for="`report-detail-${targetType}-${targetId}`">
          {{ $t('report.detail') }}
        </label>
        <textarea
          :id="`report-detail-${targetType}-${targetId}`"
          v-model="detail"
          rows="2"
          maxlength="2000"
          :placeholder="$t('report.detail')"
        ></textarea>
        <div class="row tight" style="margin-top: var(--sp-2);">
          <button class="sm" :disabled="busy" @click="submit">
            {{ $t(busy ? 'common.sending' : 'report.send') }}
          </button>
          <button type="button" class="quiet sm" @click="open = false">{{ $t('common.cancel') }}</button>
        </div>
      </template>
    </div>
  </div>
</template>

<style scoped>
.report-form { margin-top: var(--sp-2); padding: var(--sp-3); }
.report-heading { margin: 0 0 var(--sp-2); font-weight: 600; font-size: var(--step--1); }
.report-form select { margin-bottom: var(--sp-2); }
</style>
