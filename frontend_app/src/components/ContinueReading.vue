<script setup lang="ts">
import { computed } from 'vue'
import { useReadingHistory } from '@/composables/useReadingHistory'
import AppIcon from '@/components/AppIcon.vue'

// Opened and left, or finished, is not "in progress".
const { entries, forget } = useReadingHistory()
const unfinished = computed(() => entries.value.filter(e => e.percent >= 5 && e.percent < 92).slice(0, 3))
</script>

<template>
  <section v-if="unfinished.length" class="continue" aria-labelledby="continue-title">
    <h2 id="continue-title" class="section-label">{{ $t('feed.continue') }}</h2>
    <ul>
      <li v-for="e in unfinished" :key="e.id">
        <router-link :to="{ name: 'post', params: { id: e.id } }">
          <span class="continue-title">{{ e.title }}</span>
          <span class="continue-track" aria-hidden="true"><span :style="{ width: `${e.percent}%` }"></span></span>
          <span class="continue-percent">{{ $t('feed.percent_read', { n: e.percent }) }}</span>
        </router-link>
        <button type="button" class="quiet" :aria-label="$t('feed.forget', { title: e.title })" @click="forget(e.id)"><AppIcon name="close" /></button>
      </li>
    </ul>
  </section>
</template>

<style scoped>
.continue { padding-block: var(--sp-5) var(--sp-4); }
ul { display: grid; grid-template-columns: repeat(auto-fit, minmax(15rem, 1fr)); gap: var(--sp-3); margin: 0; padding: 0; list-style: none; }
li { position: relative; min-width: 0; border: 1px solid var(--border); border-radius: var(--radius); background: var(--bg-elev); }
li:hover { border-color: var(--accent); }
a { display: block; padding: var(--sp-3) 3rem var(--sp-3) var(--sp-4); color: var(--text); }
a:hover { text-decoration: none; }
.continue-title { display: block; overflow: hidden; font-weight: 600; text-overflow: ellipsis; white-space: nowrap; }
.continue-track { display: block; height: 3px; margin-block: var(--sp-2); background: var(--bg-inset); }
.continue-track span { display: block; height: 100%; background: var(--accent); }
.continue-percent { color: var(--text-dim); font-size: .8125rem; }
button { position: absolute; top: 0; right: 0; width: 2.75rem; height: 2.75rem; padding: 0; }
</style>
