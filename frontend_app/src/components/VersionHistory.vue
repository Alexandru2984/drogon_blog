<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { postsApi, type Revision } from '@/api/posts'
import { formatDateTime } from '@/lib/date'

const props = defineProps<{ postId: number }>()
const emit = defineEmits<{ (e: 'restore', version: { title: string; content: string }): void }>()

const { t } = useI18n()
const list = ref<Revision[] | null>(null)
const open = ref<{ id: number; title: string; content: string } | null>(null)
const error = ref('')

async function load(e: Event) {
  if (!(e.target as HTMLDetailsElement).open || list.value) return
  error.value = ''
  try { list.value = await postsApi.revisions(props.postId) } catch { error.value = t('common.error_generic') }
}
async function show(id: number) {
  if (open.value?.id === id) { open.value = null; return }
  error.value = ''
  try { open.value = await postsApi.revision(props.postId, id) } catch { error.value = t('common.error_generic') }
}
</script>

<template>
  <details class="versions" @toggle="load">
    <summary>{{ $t('versions.title') }}</summary>
    <p v-if="error" class="error" role="alert">{{ error }}</p>
    <p v-if="list && !list.length" class="muted">{{ $t('versions.empty') }}</p>
    <ul v-if="list?.length">
      <li v-for="r in list" :key="r.id">
        <button type="button" class="quiet version-row" :aria-expanded="open?.id === r.id" @click="show(r.id)">
          <span class="version-title">{{ r.title }}</span>
          <span class="muted">{{ $t('versions.replaced', { when: formatDateTime(r.created_at) }) }} · {{ $t('versions.chars', { n: r.length }) }}</span>
        </button>
        <div v-if="open?.id === r.id" class="version-body">
          <pre>{{ open.content }}</pre>
          <button type="button" class="ghost sm" @click="emit('restore', { title: open.title, content: open.content })">{{ $t('versions.restore') }}</button>
        </div>
      </li>
    </ul>
  </details>
</template>

<style scoped>
.versions { margin-top: var(--sp-5); border-top: 1px solid var(--border-soft); padding-top: var(--sp-3); }
summary { min-height: 2.5rem; cursor: pointer; font-weight: 600; }
ul { margin: 0; padding: 0; list-style: none; }
li { border-bottom: 1px solid var(--border-soft); }
.version-row { display: flex; flex-wrap: wrap; justify-content: space-between; gap: 0 var(--sp-4); width: 100%; padding: var(--sp-3) 0; text-align: left; white-space: normal; font-weight: 400; }
.version-title { min-width: 0; overflow-wrap: anywhere; font-weight: 500; color: var(--text); }
.version-row .muted { font-size: .8125rem; }
.version-body { padding-bottom: var(--sp-4); }
pre { max-height: 20rem; overflow: auto; white-space: pre-wrap; overflow-wrap: anywhere; font-size: .8125rem; }
</style>
