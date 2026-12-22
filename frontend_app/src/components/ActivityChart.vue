<script setup lang="ts">
import { computed, nextTick, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { usersApi } from '@/api/users'

// A year of public activity, one square per day, one column per week.
const props = defineProps<{ userId: number }>()
const { locale } = useI18n()
const counts = ref<Map<string, number> | null>(null)
const scroller = ref<HTMLElement | null>(null)
const active = ref<{ day: string; count: number } | null>(null)

watch(() => props.userId, async (id) => {
  counts.value = null
  active.value = null
  try {
    const days = await usersApi.activity(id)
    if (id !== props.userId) return
    counts.value = new Map(days.map(d => [d.day, d.count]))
    await nextTick()
    // The recent end is the interesting one, and a phone shows a third of it.
    if (scroller.value) scroller.value.scrollLeft = scroller.value.scrollWidth
  } catch { /* supporting information: the profile is complete without it */ }
}, { immediate: true })

const DAY = 86_400_000
const weeks = computed(() => {
  const today = Math.floor(Date.now() / DAY) * DAY
  const sinceMonday = (new Date(today).getUTCDay() + 6) % 7
  const start = today - (52 * 7 + sinceMonday) * DAY
  const month = new Intl.DateTimeFormat(locale.value, { month: 'short', timeZone: 'UTC' })
  let shown = -1
  return Array.from({ length: 53 }, (_, w) => {
    const first = new Date(start + w * 7 * DAY)
    const label = first.getUTCMonth() !== shown && first.getUTCDate() <= 7 ? month.format(first) : ''
    if (label) shown = first.getUTCMonth()
    return {
      label,
      days: Array.from({ length: 7 }, (_, d) => start + (w * 7 + d) * DAY)
        .filter(ts => ts <= today)
        .map(ts => {
          const day = new Date(ts).toISOString().slice(0, 10)
          return { day, count: counts.value?.get(day) ?? 0 }
        }),
    }
  })
})
const total = computed(() => [...(counts.value?.values() ?? [])].reduce((a, b) => a + b, 0))
const level = (n: number) => n === 0 ? 0 : n === 1 ? 1 : n <= 3 ? 2 : n <= 6 ? 3 : 4
const longDate = (day: string) => new Date(`${day}T00:00:00Z`)
  .toLocaleDateString(locale.value, { day: 'numeric', month: 'long', year: 'numeric', timeZone: 'UTC' })
</script>

<template>
  <section v-if="counts && total" class="card activity">
    <h2 class="activity-title">{{ $t('profile.activity', { n: total }, total) }}</h2>
    <div ref="scroller" class="activity-scroll" tabindex="0" role="img"
         :aria-label="$t('profile.activity_aria', { n: total, days: counts.size })">
      <div class="activity-grid" @pointerleave="active = null">
        <div v-for="(week, i) in weeks" :key="i" class="activity-week">
          <span class="activity-month">{{ week.label }}</span>
          <span v-for="d in week.days" :key="d.day" class="activity-day" :data-level="level(d.count)"
                @pointerenter="active = d" @click="active = d"></span>
        </div>
      </div>
    </div>
    <p class="activity-foot">
      <span>{{ active ? `${longDate(active.day)}: ${$t('profile.activity_day', { n: active.count }, active.count)}` : $t('profile.activity_note') }}</span>
      <span class="activity-key" aria-hidden="true">{{ $t('profile.less') }}<i v-for="l in 5" :key="l" class="activity-day" :data-level="l - 1"></i>{{ $t('profile.more') }}</span>
    </p>
  </section>
</template>

<style scoped>
.activity-title { margin: 0 0 var(--sp-3); font-size: var(--step-0); }
.activity-scroll { overflow-x: auto; padding-bottom: var(--sp-2); }
.activity-grid { display: grid; grid-template-columns: repeat(53, minmax(10px, 1fr)); gap: 2px; min-width: 636px; }
.activity-week { display: grid; grid-auto-rows: min-content; gap: 2px; min-width: 0; }
.activity-month { height: 1.1rem; overflow: visible; color: var(--text-dim); font-size: .6875rem; line-height: 1; white-space: nowrap; width: 0; }
.activity-day { display: block; aspect-ratio: 1; border-radius: 2px; background: var(--bg-elev2); }
.activity-day[data-level='1'] { background: var(--heat-1); }
.activity-day[data-level='2'] { background: var(--heat-2); }
.activity-day[data-level='3'] { background: var(--heat-3); }
.activity-day[data-level='4'] { background: var(--heat-4); }
.activity-foot { display: flex; flex-wrap: wrap; justify-content: space-between; gap: var(--sp-2) var(--sp-4); margin: var(--sp-2) 0 0; color: var(--text-dim); font-size: .8125rem; }
.activity-key { display: inline-flex; align-items: center; gap: 3px; }
.activity-key .activity-day { width: 11px; }
</style>
