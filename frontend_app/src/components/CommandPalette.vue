<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { useRouter, type RouteLocationRaw } from 'vue-router'
import { postsApi, type SearchHit, type TagSummary } from '@/api/posts'
import { useAuthStore } from '@/stores/auth'
import { useToastStore } from '@/stores/toast'
import { useCommandPalette } from '@/composables/useCommandPalette'
import { useTheme } from '@/composables/useTheme'
import { setLocale } from '@/i18n'
import AppIcon from '@/components/AppIcon.vue'

type Icon = InstanceType<typeof AppIcon>['$props']['name']
interface Item { key: string; icon: Icon; label: string; hint?: string; run: () => unknown }

const { open } = useCommandPalette()
const { t, locale } = useI18n()
const auth = useAuthStore()
const toasts = useToastStore()
const router = useRouter()
const { cycle } = useTheme()

const query = ref('')
const at = ref(0)
const hits = ref<SearchHit[]>([])
const tags = ref<TagSummary[]>([])
const searching = ref(false)
const input = ref<HTMLInputElement | null>(null)
const dialog = ref<HTMLElement | null>(null)
let lastFocused: HTMLElement | null = null

const go = (to: RouteLocationRaw) => () => router.push(to)
async function surprise() {
  try {
    await router.push({ name: 'post', params: { id: await postsApi.random() } })
  } catch { toasts.push(t('palette.no_random'), 'error') }
}

const actions = computed<Item[]>(() => [
  { key: 'home', icon: 'home', label: t('nav.feed'), run: go('/') },
  { key: 'tags', icon: 'tag', label: t('nav.tags'), run: go('/tags') },
  { key: 'random', icon: 'shuffle', label: t('palette.random'), run: surprise },
  ...(auth.isAuthed ? [
    { key: 'new', icon: 'write', label: t('nav.new_post'), run: go('/posts/new') },
    { key: 'saved', icon: 'bookmark', label: t('nav.saved'), run: go('/bookmarks') },
    { key: 'drafts', icon: 'edit', label: t('nav.drafts'), run: go('/drafts') },
    { key: 'notifications', icon: 'bell', label: t('nav.notifications'), run: go('/notifications') },
    { key: 'messages', icon: 'message', label: t('nav.messages'), run: go('/messages') },
    { key: 'stats', icon: 'chart', label: t('nav.stats'), run: go('/stats') },
    { key: 'profile', icon: 'user', label: t('nav.profile'), run: go({ name: 'profile', params: { id: auth.user!.id } }) },
  ] as Item[] : [
    { key: 'login', icon: 'user', label: t('nav.login'), run: go('/login') },
  ] as Item[]),
  { key: 'theme', icon: 'moon', label: t('palette.theme'), run: cycle },
  { key: 'locale', icon: 'message', label: t('palette.locale'), run: () => setLocale(locale.value === 'ro' ? 'en' : 'ro') },
])

// "stiinta" finds "Știință": nobody types diacritics into a search box.
const fold = (s: string) => s.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase()

const items = computed<Item[]>(() => {
  const q = fold(query.value.trim())
  if (!q) return actions.value
  const found: Item[] = hits.value.slice(0, 6).map(h => ({
    key: `post-${h.id}`, icon: 'right', label: h.title, hint: h.author?.username,
    run: go({ name: 'post', params: { id: h.id } }),
  }))
  const topics: Item[] = tags.value.filter(tag => fold(tag.label).includes(q)).slice(0, 4).map(tag => ({
    key: `tag-${tag.slug}`, icon: 'tag', label: tag.label, hint: String(tag.count),
    run: go({ name: 'tag', params: { slug: tag.slug } }),
  }))
  return [
    ...found, ...topics, ...actions.value.filter(a => fold(a.label).includes(q)),
    { key: 'search', icon: 'search', label: t('palette.search_all', { q: query.value.trim() }),
      run: go({ name: 'search', query: { q: query.value.trim() } }) },
  ]
})

let timer: ReturnType<typeof setTimeout> | undefined
let sequence = 0
watch(query, (value) => {
  at.value = 0
  clearTimeout(timer)
  const q = value.trim()
  const current = ++sequence
  if (q.length < 2) { hits.value = []; searching.value = false; return }
  searching.value = true
  timer = setTimeout(async () => {
    try {
      const found = await postsApi.search(q)
      if (current === sequence) hits.value = found.posts
    } catch {
      if (current === sequence) hits.value = []
    } finally {
      if (current === sequence) searching.value = false
    }
  }, 220)
})
watch(items, list => { if (at.value >= list.length) at.value = 0 })

function run(item?: Item) {
  if (!item) return
  open.value = false
  item.run()
}

function onKey(e: KeyboardEvent) {
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); open.value = false }
  else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
    e.preventDefault()
    const n = items.value.length
    at.value = (at.value + (e.key === 'ArrowDown' ? 1 : n - 1)) % n
    nextTick(() => dialog.value?.querySelector('[aria-selected="true"]')?.scrollIntoView({ block: 'nearest' }))
  }
  else if (e.key === 'Enter' && !e.isComposing) { e.preventDefault(); run(items.value[at.value]) }
  // The input is the only stop; the list is driven with the arrows.
  else if (e.key === 'Tab') e.preventDefault()
}

function onGlobalKey(e: KeyboardEvent) {
  if (e.defaultPrevented || e.isComposing) return
  if ((e.ctrlKey || e.metaKey) && !e.shiftKey && !e.altKey && e.key.toLowerCase() === 'k') {
    e.preventDefault()
    open.value = !open.value
  } else if (e.key === '/' && !e.ctrlKey && !e.metaKey && !e.altKey && !open.value) {
    const el = e.target as HTMLElement | null
    if (el?.closest?.('input, textarea, select, [contenteditable="true"], [role="dialog"]')) return
    e.preventDefault()
    open.value = true
  }
}
onMounted(() => window.addEventListener('keydown', onGlobalKey))
onBeforeUnmount(() => { window.removeEventListener('keydown', onGlobalKey); clearTimeout(timer) })

watch(open, async (now) => {
  document.body.style.overflow = now ? 'hidden' : ''
  if (now) {
    lastFocused = document.activeElement as HTMLElement | null
    query.value = ''
    hits.value = []
    at.value = 0
    if (!tags.value.length) postsApi.listTags().then(v => { tags.value = v }).catch(() => {})
    await nextTick()
    input.value?.focus()
  } else if (lastFocused && document.contains(lastFocused)) {
    lastFocused.focus()
  }
})
</script>

<template>
  <div v-if="open" class="palette-backdrop" @pointerdown.self="open = false">
    <div ref="dialog" class="palette" role="dialog" aria-modal="true" :aria-label="$t('palette.title')" @keydown="onKey">
      <div class="palette-input">
        <AppIcon name="search" />
        <input ref="input" v-model="query" type="text" role="combobox" aria-expanded="true" aria-controls="palette-list"
               :aria-activedescendant="items[at] ? `palette-${at}` : undefined" :aria-label="$t('palette.title')"
               :placeholder="$t('palette.placeholder')" autocomplete="off" spellcheck="false" maxlength="100" />
        <button type="button" class="quiet" :aria-label="$t('a11y.close')" @click="open = false"><AppIcon name="close" /></button>
      </div>
      <ul id="palette-list" role="listbox" :aria-label="$t('palette.title')" :aria-busy="searching">
        <li v-for="(item, i) in items" :id="`palette-${i}`" :key="item.key" role="option" :aria-selected="i === at"
            @pointermove="at = i" @click="run(item)">
          <AppIcon :name="item.icon" /><span class="palette-label">{{ item.label }}</span><span v-if="item.hint" class="palette-hint">{{ item.hint }}</span>
        </li>
      </ul>
      <p class="palette-foot" aria-hidden="true"><kbd>↑</kbd><kbd>↓</kbd> {{ $t('palette.move') }} <kbd>Enter</kbd> {{ $t('palette.choose') }} <kbd>Esc</kbd> {{ $t('palette.close') }}</p>
    </div>
  </div>
</template>

<style scoped>
.palette-backdrop { position: fixed; inset: 0; z-index: 100; display: flex; align-items: flex-start; justify-content: center; padding: 12vh var(--sp-4) var(--sp-4); background: rgb(0 0 0 / .5); }
.palette { display: flex; flex-direction: column; width: min(38rem, 100%); max-height: 70vh; border: 1px solid var(--border); border-radius: var(--radius-lg); background: var(--bg-elev); box-shadow: var(--shadow-lg); overflow: hidden; }
.palette-input { display: flex; align-items: center; gap: var(--sp-3); padding-left: var(--sp-4); border-bottom: 1px solid var(--border); color: var(--text-dim); }
.palette-input input { flex: 1; min-width: 0; height: 3.5rem; padding: 0; border: 0; background: transparent; outline: 0; box-shadow: none; font-size: 1rem; }
.palette-input button { width: 3.25rem; height: 3.5rem; padding: 0; }
.palette:focus-within { border-color: var(--accent); }
ul { flex: 1; min-height: 0; margin: 0; padding: var(--sp-2); overflow-y: auto; list-style: none; }
li { display: flex; align-items: center; gap: var(--sp-3); min-height: 2.75rem; padding: var(--sp-2) var(--sp-3); border-radius: var(--radius-sm); cursor: pointer; }
li .app-icon { color: var(--text-dim); }
li[aria-selected='true'] { background: var(--accent-soft); }
li[aria-selected='true'] .app-icon { color: var(--accent); }
.palette-label { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.palette-hint { flex: none; margin-left: auto; color: var(--text-dim); font-size: .8125rem; }
.palette-foot { margin: 0; padding: var(--sp-2) var(--sp-4); border-top: 1px solid var(--border-soft); color: var(--text-dim); font-size: .75rem; }
.palette-foot kbd:not(:first-child, :nth-child(2)) { margin-left: var(--sp-3); }
@media (max-width: 600px) { .palette-backdrop { padding: 0; } .palette { width: 100%; max-height: 100dvh; height: 100dvh; border: 0; border-radius: 0; } .palette-foot { display: none; } }
</style>
