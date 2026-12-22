<script setup lang="ts">
import { ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { postsApi, type SeriesPage } from '@/api/posts'
import { usePageMeta } from '@/composables/usePageMeta'
import PostCardSkeleton from '@/components/PostCardSkeleton.vue'
import PostMeta from '@/components/PostMeta.vue'

const props = defineProps<{ id: number }>()
const { t } = useI18n()
const { setPageMeta } = usePageMeta()
const series = ref<SeriesPage | null>(null)
const error = ref('')

watch(() => props.id, async (id) => {
  series.value = null
  error.value = ''
  try {
    const found = await postsApi.series(id)
    if (id !== props.id) return
    series.value = found
    setPageMeta({ title: found.title, description: t('series.by', { name: found.author.username }) })
  } catch (e: any) {
    if (id === props.id) error.value = e?.response?.status === 404 ? t('series.missing') : t('common.error_generic')
  }
}, { immediate: true })
</script>

<template>
  <div v-if="error" class="empty-state" role="alert">
    <p class="error">{{ error }}</p>
    <router-link to="/" class="btn ghost">{{ $t('common.back_to_feed') }}</router-link>
  </div>
  <PostCardSkeleton v-else-if="!series" :count="3" />
  <template v-else>
    <header class="series-head">
      <p class="section-label">{{ $t('series.label') }}</p>
      <h1 class="page-title">{{ series.title }}</h1>
      <p class="muted">
        <i18n-t keypath="series.by" tag="span"><template #name><router-link :to="{ name: 'profile', params: { id: series.author.id } }">{{ series.author.username }}</router-link></template></i18n-t>
        · {{ $t('series.count', { n: series.posts.length }, series.posts.length) }}
      </p>
      <router-link :to="{ name: 'post', params: { id: series.posts[0].id } }" class="btn">{{ $t('series.start') }}</router-link>
    </header>
    <ol class="series-list">
      <li v-for="p in series.posts" :key="p.id">
        <h2><router-link :to="{ name: 'post', params: { id: p.id } }">{{ p.title }}</router-link></h2>
        <p v-if="p.excerpt" class="series-excerpt">{{ p.excerpt }}</p>
        <PostMeta :reading-minutes="p.reading_minutes" :view-count="p.view_count" />
      </li>
    </ol>
  </template>
</template>

<style scoped>
.series-head { padding-bottom: var(--sp-5); border-bottom: 1px solid var(--border); }
.series-head h1 { margin-bottom: var(--sp-2); overflow-wrap: anywhere; }
.series-list { list-style: none; margin: 0; padding: 0; counter-reset: part; }
.series-list li { position: relative; counter-increment: part; padding: var(--sp-5) 0 var(--sp-5) 3.5rem; border-bottom: 1px solid var(--border-soft); }
.series-list li::before { content: counter(part); position: absolute; left: 0; top: var(--sp-5); color: var(--accent); font: italic 2rem/1 var(--font-heading); }
.series-list h2 { margin: 0 0 var(--sp-2); font-size: var(--step-1); overflow-wrap: anywhere; }
.series-list h2 a { color: var(--text); }
.series-excerpt { margin: 0 0 var(--sp-2); color: var(--text-dim); display: -webkit-box; -webkit-line-clamp: 2; line-clamp: 2; -webkit-box-orient: vertical; overflow: hidden; }
</style>
