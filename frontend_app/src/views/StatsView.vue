<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { usersApi, type AuthorStats } from '@/api/users'

const { locale } = useI18n()
const stats = ref<AuthorStats | null>(null)
const failed = ref(false)
const active = ref<number | null>(null)

async function load() {
  failed.value = false
  try { stats.value = await usersApi.myStats() } catch { failed.value = true }
}
onMounted(load)

const TILES = ['views', 'likes', 'comments', 'saves', 'followers', 'posts'] as const
const number = (n: number) => n.toLocaleString(locale.value)
const day = (d: string, month: 'short' | 'long' = 'short') => new Date(`${d}T00:00:00Z`)
  .toLocaleDateString(locale.value, { day: 'numeric', month, timeZone: 'UTC' })

// The axis ends on a round number, so the tallest bar rarely touches the top.
const top = computed(() => {
  const max = Math.max(4, ...(stats.value?.daily.map(d => d.views) ?? []))
  const unit = 10 ** Math.floor(Math.log10(max))
  return [1, 1.5, 2, 3, 4, 5, 6, 8].map(m => m * unit).find(v => v >= max && v % 2 === 0) ?? 10 * unit
})
const month = computed(() => stats.value?.daily.reduce((sum, d) => sum + d.views, 0) ?? 0)
const shown = computed(() => active.value === null ? null : stats.value?.daily[active.value] ?? null)
</script>

<template>
  <h1 class="page-title">{{ $t('nav.stats') }}</h1>
  <div v-if="failed" class="empty-state" role="alert">
    <p class="error">{{ $t('common.error_generic') }}</p>
    <button type="button" class="ghost" @click="load">{{ $t('feed.retry') }}</button>
  </div>
  <div v-else-if="!stats" class="card" aria-busy="true"><div class="skeleton line"></div><div class="skeleton line" style="height: 12em;"></div></div>
  <template v-else>
    <dl class="tiles">
      <div v-for="key in TILES" :key="key" class="tile"><dt>{{ $t(`stats.${key}`) }}</dt><dd>{{ number(stats.totals[key]) }}</dd></div>
    </dl>

    <section class="card chart" aria-labelledby="stats-daily">
      <div class="chart-head">
        <h2 id="stats-daily">{{ $t('stats.daily') }}</h2>
        <p aria-live="polite">
          <template v-if="shown"><strong>{{ number(shown.views) }}</strong> {{ day(shown.day, 'long') }}</template>
          <template v-else><strong>{{ number(month) }}</strong> {{ $t('stats.total_30') }}</template>
        </p>
      </div>
      <div class="plot" @pointerleave="active = null">
        <span v-for="f in [1, 0.5, 0]" :key="f" class="gridline" :style="{ bottom: `${f * 100}%` }"><i>{{ number(top * f) }}</i></span>
        <div class="bars">
          <button v-for="(d, i) in stats.daily" :key="d.day" type="button" class="bar"
                  :class="{ dim: active !== null && active !== i }" :aria-label="`${day(d.day, 'long')}: ${number(d.views)}`"
                  @pointerenter="active = i" @focus="active = i" @blur="active = null" @click="active = i">
            <span :style="{ height: `${(d.views / top) * 100}%` }"></span>
          </button>
        </div>
      </div>
      <div class="axis" aria-hidden="true"><span>{{ day(stats.daily[0].day) }}</span><span>{{ day(stats.daily[14].day) }}</span><span>{{ day(stats.daily[29].day) }}</span></div>
      <p class="muted chart-note">{{ $t('stats.note') }}</p>
    </section>

    <section v-if="stats.top.length" class="card">
      <h2>{{ $t('stats.top') }}</h2>
      <div class="table-scroll">
        <table>
          <thead><tr><th scope="col">{{ $t('pages.post') }}</th><th scope="col">{{ $t('stats.views') }}</th><th scope="col">{{ $t('stats.likes') }}</th><th scope="col">{{ $t('stats.comments') }}</th></tr></thead>
          <tbody>
            <tr v-for="p in stats.top" :key="p.id">
              <th scope="row"><router-link :to="{ name: 'post', params: { id: p.id } }">{{ p.title }}</router-link></th>
              <td>{{ number(p.view_count ?? 0) }}</td><td>{{ number(p.likes_count ?? 0) }}</td><td>{{ number(p.comment_count ?? 0) }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </section>
    <div v-else class="empty-state">
      <p>{{ $t('stats.empty') }}</p>
      <router-link to="/posts/new" class="btn">{{ $t('feed.start_writing') }}</router-link>
    </div>
  </template>
</template>

<style scoped>
h2 { margin: 0 0 var(--sp-3); font-size: var(--step-1); }
.tiles { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: var(--sp-3); margin: 0 0 var(--sp-4); }
.tile { padding: var(--sp-4); border: 1px solid var(--border); border-radius: var(--radius); background: var(--bg-elev); }
.tile dt { color: var(--text-dim); font-size: .8125rem; overflow-wrap: anywhere; }
.tile dd { margin: var(--sp-1) 0 0; font-size: var(--step-2); font-weight: 600; line-height: 1.2; }
.chart-head { display: flex; flex-wrap: wrap; align-items: baseline; justify-content: space-between; gap: var(--sp-1) var(--sp-4); }
.chart-head p { margin: 0; color: var(--text-dim); font-size: .875rem; }
.chart-head strong { color: var(--text); font-size: var(--step-0); }
.plot { position: relative; height: 12rem; margin: var(--sp-5) 0 0 2.75rem; }
.gridline { position: absolute; left: 0; right: 0; border-top: 1px solid var(--border-soft); }
.gridline i { position: absolute; right: 100%; padding-right: var(--sp-2); transform: translateY(-50%); color: var(--text-dim); font-size: .75rem; font-style: normal; font-variant-numeric: tabular-nums; }
.bars { position: absolute; inset: 0; display: grid; grid-template-columns: repeat(30, minmax(0, 1fr)); }
.bar { display: flex; align-items: flex-end; justify-content: center; min-width: 0; min-height: 0; height: 100%; padding: 0 1px; border: 0; border-radius: 0; background: transparent; box-shadow: none; }
.bar:hover { background: transparent; }
.bar span { display: block; width: 100%; max-width: 24px; border-radius: 4px 4px 0 0; background: var(--heat-3); }
.bar.dim span { opacity: .45; }
.axis { display: flex; justify-content: space-between; margin: var(--sp-2) 0 0 2.75rem; color: var(--text-dim); font-size: .75rem; }
.chart-note { margin: var(--sp-3) 0 0; font-size: .8125rem; }
.table-scroll { overflow-x: auto; }
table { width: 100%; border-collapse: collapse; font-size: .9375rem; }
th, td { padding: var(--sp-3) var(--sp-2); border-bottom: 1px solid var(--border-soft); text-align: right; font-variant-numeric: tabular-nums; }
thead th { color: var(--text-dim); font-size: .8125rem; font-weight: 500; }
th:first-child { padding-left: 0; text-align: left; font-weight: 500; overflow-wrap: anywhere; }
@media (max-width: 480px) { .tile { padding: var(--sp-3); } .plot, .axis { margin-left: 2rem; } }
</style>
