<script setup lang="ts">
import { computed } from 'vue'
import type { PostSeries } from '@/api/posts'
import AppIcon from '@/components/AppIcon.vue'

// `ends` renders the previous/next pair for the foot of the article instead
// of the overview for its head.
const props = defineProps<{ series: PostSeries; postId: number; ends?: boolean }>()
const at = computed(() => props.series.posts.findIndex(p => p.id === props.postId))
const previous = computed(() => props.series.posts[at.value - 1])
const next = computed(() => props.series.posts[at.value + 1])
</script>

<template>
  <nav v-if="ends && (previous || next)" class="series-ends" :aria-label="series.title">
    <router-link v-if="previous" :to="{ name: 'post', params: { id: previous.id } }" class="series-step">
      <span class="series-dir"><AppIcon name="left" />{{ $t('series.previous') }}</span>{{ previous.title }}
    </router-link>
    <router-link v-if="next" :to="{ name: 'post', params: { id: next.id } }" class="series-step series-next">
      <span class="series-dir">{{ $t('series.next') }}<AppIcon name="right" /></span>{{ next.title }}
    </router-link>
  </nav>
  <details v-else-if="!ends" class="series">
    <summary>
      <AppIcon name="series" />
      <span class="series-name">{{ series.title }}</span>
      <span class="series-part">{{ $t('series.part', { n: at + 1, total: series.posts.length }) }}</span>
    </summary>
    <ol>
      <li v-for="p in series.posts" :key="p.id">
        <strong v-if="p.id === postId" aria-current="page">{{ p.title }}</strong>
        <router-link v-else :to="{ name: 'post', params: { id: p.id } }">{{ p.title }}</router-link>
      </li>
    </ol>
    <router-link :to="{ name: 'series', params: { id: series.id } }" class="link-action">{{ $t('series.open') }}</router-link>
  </details>
</template>

<style scoped>
.series { margin-bottom: var(--sp-5); padding: 0 var(--sp-4); border: 1px solid var(--border); border-left: 3px solid var(--accent); border-radius: var(--radius); background: var(--bg-elev); }
.series[open] { padding-bottom: var(--sp-4); }
summary { display: flex; align-items: center; gap: var(--sp-3); min-height: 3rem; cursor: pointer; list-style: none; }
summary::-webkit-details-marker { display: none; }
summary .app-icon { color: var(--accent); }
.series-name { min-width: 0; font-weight: 600; overflow-wrap: anywhere; }
.series-part { flex: none; margin-left: auto; color: var(--text-dim); font-size: .875rem; }
ol { margin: var(--sp-2) 0 var(--sp-3); padding-left: 1.5rem; }
li { padding-block: var(--sp-1); overflow-wrap: anywhere; }
.series-ends { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: var(--sp-3); margin-top: var(--sp-5); }
.series-step { display: flex; flex-direction: column; gap: var(--sp-1); padding: var(--sp-4); border: 1px solid var(--border); border-radius: var(--radius); color: var(--text); font-weight: 600; overflow-wrap: anywhere; }
.series-step:hover { border-color: var(--accent); text-decoration: none; }
.series-next { grid-column: 2; text-align: right; }
.series-dir { color: var(--text-dim); font-size: .8125rem; font-weight: 400; }
@media (max-width: 480px) { .series-ends { grid-template-columns: minmax(0, 1fr); } .series-next { grid-column: 1; } }
</style>
