<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { postsApi, type Post, type TagSummary } from '@/api/posts'
import { socialApi } from '@/api/social'
import { useAuthStore } from '@/stores/auth'
import AppIcon from '@/components/AppIcon.vue'
import ContinueReading from '@/components/ContinueReading.vue'
import PostCard from '@/components/PostCard.vue'
import PostCardSkeleton from '@/components/PostCardSkeleton.vue'

const PAGE_SIZE = 12
const auth = useAuthStore()
const route = useRoute()
const router = useRouter()
const { t } = useI18n()
type FeedMode = 'latest' | 'popular' | 'discussed' | 'following'
const activeTab = computed<FeedMode>(() => {
  const value = route.query.feed
  if (value === 'popular' || value === 'discussed') return value
  return value === 'following' && auth.isAuthed ? 'following' : 'latest'
})
const selectedTag = computed(() => typeof route.query.tag === 'string' ? route.query.tag.slice(0, 80) : '')
const period = computed<'all' | 'week' | 'month'>(() =>
  route.query.period === 'week' || route.query.period === 'month' ? route.query.period : 'all')
const minutes = computed(() => route.query.read === '5' || route.query.read === '10' ? Number(route.query.read) : 0)
const filtersOpen = ref(false)
const filtered = computed(() => !!selectedTag.value || period.value !== 'all' || minutes.value > 0)
const posts = ref<Post[]>([])
const nextPage = ref<number | null>(0)
const loading = ref(false)
const error = ref('')
const sentinel = ref<HTMLElement | null>(null)
const tags = ref<TagSummary[]>([])
const tabs = computed(() => [
  { key: 'latest', label: t('feed.tab_latest') },
  { key: 'popular', label: t('feed.tab_popular') },
  { key: 'discussed', label: t('feed.tab_discussed') },
  ...(auth.isAuthed ? [{ key: 'following', label: t('feed.tab_following') }] : []),
])
let observer: IntersectionObserver | null = null
let loadSeq = 0
let controller: AbortController | null = null
let disposed = false

async function loadMore(reset = false) {
  if (!reset && (loading.value || nextPage.value === null)) return
  controller?.abort()
  controller = new AbortController()
  const seq = ++loadSeq
  if (reset) { posts.value = []; nextPage.value = 0 }
  loading.value = true
  error.value = ''
  try {
    const mode = activeTab.value
    const page = mode === 'following'
      ? await socialApi.followingFeedPage({ before: nextPage.value || undefined, limit: PAGE_SIZE })
      : await postsApi.discover({ sort: mode, period: period.value, tag: selectedTag.value || undefined,
          max_minutes: minutes.value, offset: nextPage.value ?? 0, limit: PAGE_SIZE }, controller.signal)
    if (seq !== loadSeq || disposed) return
    const seen = new Set(posts.value.map(p => p.id))
    for (const post of page.posts) {
      if (!seen.has(post.id)) { posts.value.push(post); seen.add(post.id) }
    }
    nextPage.value = ('next_offset' in page ? page.next_offset : page.next_cursor) ?? null
  } catch (e: any) {
    if (seq !== loadSeq || disposed || e?.code === 'ERR_CANCELED') return
    error.value = errorText(e, t('feed.load_error'))
  } finally {
    if (seq === loadSeq && !disposed) loading.value = false
  }
}

function setFilter(key: string, value: string) {
  router.replace({ query: { ...route.query, [key]: value || undefined } })
}
function clearFilters() {
  router.replace({ query: { ...route.query, tag: undefined, period: undefined, read: undefined } })
}
watch([activeTab, selectedTag, period, minutes, () => auth.user?.id], () => loadMore(true), { immediate: true })
onMounted(() => {
  postsApi.listTags().then(value => { if (!disposed) tags.value = value }).catch(() => {})
  observer = new IntersectionObserver(entries => {
    if (!error.value && entries.some(e => e.isIntersecting)) loadMore()
  }, { rootMargin: '200px 0px' })
  if (sentinel.value) observer.observe(sentinel.value)
})
onBeforeUnmount(() => { disposed = true; ++loadSeq; controller?.abort(); observer?.disconnect() })
</script>

<template>
  <section class="journal-masthead" aria-labelledby="feed-title">
    <div class="masthead-topline"><p class="section-label">{{ $t('journal.eyebrow') }}</p><span class="masthead-wordmark" aria-hidden="true">M /</span></div>
    <div class="masthead-line"><h1 id="feed-title">{{ $t('journal.heading') }}<br /><em>{{ $t('journal.heading_emphasis') }}</em></h1>
      <div class="masthead-note"><span class="masthead-rule" aria-hidden="true"></span><p class="journal-intro">{{ $t('journal.intro') }}</p><a href="/feed.xml" class="text-link"><AppIcon name="rss" />{{ $t('feed.rss') }}</a></div>
    </div>
  </section>

  <ContinueReading />

  <div class="journal-layout">
    <section class="journal-feed" :aria-label="$t('feed.heading')">
      <div class="feed-controls">
        <div class="feed-toolbar">
          <div class="feed-modes" role="group" :aria-label="$t('feed.mode_aria')">
            <button v-for="tab in tabs" :key="tab.key" type="button" class="quiet sm"
              :class="{ active: activeTab === tab.key }" :aria-pressed="activeTab === tab.key"
              @click="setFilter('feed', tab.key === 'latest' ? '' : tab.key)">{{ tab.label }}</button>
          </div>
          <button v-if="activeTab !== 'following'" type="button" class="quiet sm filter-toggle"
            :aria-expanded="filtersOpen" aria-controls="feed-filters" @click="filtersOpen = !filtersOpen">
            {{ $t('feed.filters') }}<span v-if="filtered" class="filter-count">{{ [!!selectedTag, period !== 'all', minutes > 0].filter(Boolean).length }}</span><span aria-hidden="true">{{ filtersOpen ? '−' : '+' }}</span>
          </button>
        </div>
        <div v-if="activeTab !== 'following'" id="feed-filters" v-show="filtersOpen" class="discovery-filters" role="group" :aria-label="$t('feed.filters')">
          <div class="filter-field"><label for="feed-topic">{{ $t('feed.topic') }}</label>
            <select id="feed-topic" :value="selectedTag" @change="setFilter('tag', ($event.target as HTMLSelectElement).value)">
              <option value="">{{ $t('feed.all_topics') }}</option>
              <option v-if="selectedTag && !tags.some(tag => tag.slug === selectedTag)" :value="selectedTag">#{{ selectedTag }}</option>
              <option v-for="tag in tags" :key="tag.slug" :value="tag.slug">{{ tag.label }} ({{ tag.count }})</option>
            </select>
          </div>
          <div class="filter-field"><label for="feed-period">{{ $t('feed.period') }}</label>
            <select id="feed-period" :value="period" @change="setFilter('period', ($event.target as HTMLSelectElement).value)">
              <option value="all">{{ $t('feed.all_time') }}</option><option value="week">{{ $t('feed.week') }}</option><option value="month">{{ $t('feed.month') }}</option>
            </select>
          </div>
          <div class="filter-field"><label for="feed-reading">{{ $t('feed.reading_time') }}</label>
            <select id="feed-reading" :value="minutes" @change="setFilter('read', ($event.target as HTMLSelectElement).value)">
              <option value="0">{{ $t('feed.any_length') }}</option><option value="5">{{ $t('feed.under_five') }}</option><option value="10">{{ $t('feed.under_ten') }}</option>
            </select>
          </div>
        </div>
        <button v-if="filtered && activeTab !== 'following'" type="button" class="quiet sm clear-filters" @click="clearFilters">{{ $t('feed.reset_filters') }}</button>
      </div>
      <div v-if="error" class="feed-error" role="alert"><p class="error">{{ error }}</p><button type="button" class="ghost" @click="loadMore(!posts.length)">{{ $t('feed.retry') }}</button></div>
      <PostCardSkeleton v-if="loading && !posts.length" :count="3" />
      <div v-else-if="!posts.length && !error" class="empty-state journal-empty">
        <h2>{{ $t('journal.empty_title') }}</h2>
        <p>{{ $t(activeTab === 'following' ? 'feed.following_empty' : filtered ? 'feed.no_matches' : 'feed.empty') }}</p>
        <button v-if="activeTab === 'following'" type="button" class="ghost" @click="setFilter('feed', '')">{{ $t('feed.browse_latest') }}</button>
        <button v-else-if="filtered" type="button" class="ghost" @click="clearFilters">{{ $t('feed.reset_filters') }}</button>
        <router-link v-else :to="auth.isAuthed ? '/posts/new' : '/register'" class="btn">{{ $t('feed.start_writing') }}</router-link>
      </div>
      <PostCard v-for="(post, index) in posts" :key="post.id" :post="post" :featured="index === 0" clamp />
      <div ref="sentinel" aria-hidden="true"></div>
      <div class="feed-pagination" aria-live="polite" :aria-busy="loading">
        <span v-if="loading && !posts.length" class="visually-hidden">{{ $t('common.loading') }}</span>
        <PostCardSkeleton v-if="loading && posts.length" :count="1" />
        <button v-if="!loading && !error && nextPage !== null && posts.length" type="button" class="ghost" @click="loadMore()">{{ $t('feed.load_more') }}</button>
        <p v-if="!loading && !error && nextPage === null && posts.length" class="muted">{{ $t('feed.end') }}</p>
      </div>
    </section>

    <aside class="journal-aside">
      <section class="journal-about">
        <p class="section-label">{{ $t('journal.about_label') }}</p>
        <span class="aside-monogram" aria-hidden="true">m<span>.</span></span>
        <h2>{{ $t('journal.about_heading') }}</h2><p>{{ $t('journal.about_text') }}</p>
        <router-link :to="auth.isAuthed ? '/posts/new' : '/register'" class="btn">{{ $t(auth.isAuthed ? 'feed.start_writing' : 'feed.join') }}</router-link>
      </section>
      <section class="journal-topics">
        <h2 class="section-label">{{ $t('journal.topics_label') }}</h2>
        <ul v-if="tags.length"><li v-for="tag in tags.slice(0, 7)" :key="tag.slug"><router-link :to="{ name: 'tag', params: { slug: tag.slug } }"><span>{{ tag.label }}</span><span class="topic-count">{{ tag.count }}</span></router-link></li></ul>
        <p v-else class="muted">{{ $t('journal.empty_topics') }}</p>
        <router-link to="/tags" class="text-link">{{ $t('feed.all_tags') }}</router-link>
      </section>
      <section class="journal-rss"><AppIcon name="rss" /><h2>{{ $t('journal.rss_heading') }}</h2><p>{{ $t('journal.rss_text') }}</p><a href="/feed.xml" class="text-link">{{ $t('feed.rss') }}</a></section>
    </aside>
  </div>
</template>

<style scoped>
.journal-masthead { padding-block: 1.5rem 3.75rem; border-bottom: 1px solid var(--text); }
.masthead-topline { display: flex; align-items: center; justify-content: space-between; margin-bottom: 1.25rem; }
.masthead-topline .section-label { margin: 0; }
.masthead-wordmark { color: var(--accent); font-family: var(--font-mono); font-size: .875rem; }
.masthead-line { display: flex; align-items: flex-end; justify-content: space-between; gap: 3rem; }
.journal-masthead h1 { font-size: clamp(3.2rem, 6.7vw, 6rem); letter-spacing: -.055em; line-height: 1.02; font-weight: 400; margin: 0; }
.journal-masthead h1 em { font-weight: 400; color: var(--accent); }
.masthead-note { flex: 0 0 15rem; padding-bottom: .15rem; }
.masthead-rule { display: block; width: 2rem; height: 2px; background: var(--accent); margin-bottom: 1.5rem; }
.journal-intro { margin: 0 0 .5rem; color: var(--text-dim); line-height: 1.7; font-size: 1rem; }
.masthead-note .text-link { font-size: .8125rem; }
.journal-layout { display: grid; grid-template-columns: minmax(0, 1fr) 16.5rem; gap: 4rem; padding-top: 1.5rem; }
.journal-feed { min-width: 0; }
.feed-controls { border-bottom: 1px solid var(--border); }
.feed-toolbar { display: flex; align-items: center; justify-content: space-between; gap: .75rem; flex-wrap: wrap; }
.feed-modes { display: flex; flex-wrap: wrap; gap: 1.5rem; }
.feed-modes button { border-radius: 0; padding: .8rem 0; border-bottom: 2px solid transparent; font-size: .875rem; }
.feed-modes button:hover { background: transparent; }
.feed-modes .active { color: var(--text); border-bottom-color: var(--accent); }
.filter-toggle { padding-inline: 0; font-size: .8125rem; }
.filter-count { color: var(--accent); }
.discovery-filters { display: grid; grid-template-columns: 1.2fr 1fr 1fr; gap: .75rem; padding-block: 1.25rem; }
.filter-field { min-width: 0; }
.discovery-filters label { font-size: .875rem; color: var(--text-dim); }
.discovery-filters select { display: block; width: 100%; min-width: 0; margin-top: .5rem; }
.clear-filters { margin-bottom: .75rem; }
.feed-error { padding-block: 2rem; }
.feed-pagination { text-align: center; padding-block: 2rem; }
.journal-aside { padding-top: .85rem; }
.journal-aside section { padding-block: 0 2rem; margin-bottom: 2rem; border-bottom: 1px solid var(--border); }
.journal-aside section:last-child { border-bottom: 0; margin-bottom: 0; }
.journal-about { border-top: 3px solid var(--accent); padding-top: 1.5rem !important; }
.journal-aside h2:not(.section-label) { font-size: 1.8rem; line-height: 1.15; letter-spacing: -.035em; font-weight: 400; }
.journal-aside p:not(.section-label) { color: var(--text-dim); font-size: .9375rem; }
.journal-aside .btn { font-size: .875rem; background: transparent; color: var(--text); border-color: var(--border); margin-top: .5rem; }
.journal-aside .btn:hover { border-color: var(--accent); color: var(--accent); }
.aside-monogram { display: block; font-family: var(--font-heading); font-size: 4.5rem; font-style: italic; line-height: 1; letter-spacing: -.1em; margin: .5rem 0 1.5rem; }
.aside-monogram span { color: var(--accent); }
.journal-topics ul { list-style: none; padding: 0; margin: 0 0 .75rem; }
.journal-topics li a { display: flex; justify-content: space-between; align-items: center; min-height: 2.85rem; gap: 1rem; color: var(--text); border-bottom: 1px solid var(--border-soft); font-size: .9375rem; }
.journal-topics li a:hover { color: var(--accent); text-decoration: none; }
.topic-count { color: var(--text-dim); font-family: var(--font-mono); font-size: .75rem; }
.journal-rss > svg { color: var(--accent); width: 1.5rem; height: 1.5rem; margin-bottom: 1rem; }
.journal-empty { padding-block: 4rem; }
@media (max-width: 1000px) { .journal-layout { grid-template-columns: minmax(0, 1fr) 14rem; gap: 2.5rem; } .masthead-line { gap: 2rem; } .masthead-note { flex-basis: 13rem; } }
@media (max-width: 680px) { .journal-masthead { padding-block: 1rem 2rem; } .masthead-topline { margin-bottom: 1.75rem; } .masthead-line { display: block; } .journal-masthead h1 { font-size: clamp(2.6rem, 9.5vw, 4rem); } .masthead-note { margin-top: 1.75rem; max-width: 36ch; } .masthead-rule { display: none; } .journal-intro { font-size: .9375rem; } .journal-layout { grid-template-columns: minmax(0, 1fr); gap: 1rem; padding-top: .75rem; } .journal-aside { border-top: 1px solid var(--text); padding-top: 2rem; } .journal-about { display: none; } .journal-topics ul { display: grid; grid-template-columns: 1fr 1fr; column-gap: 1.5rem; } .feed-toolbar { display: grid; grid-template-columns: minmax(0, 1fr) auto; gap: .75rem; } .feed-modes { min-width: 0; gap: 1.25rem; flex-wrap: nowrap; overflow-x: auto; scrollbar-width: thin; } .feed-modes button { flex: 0 0 auto; white-space: nowrap; } .filter-toggle { min-height: 2.75rem; padding-inline: .25rem; } }
@media (max-width: 480px) { .discovery-filters { grid-template-columns: 1fr; } }
</style>
