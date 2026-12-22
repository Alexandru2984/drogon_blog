<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { formatDateTime, isoDate as toIsoDate } from '@/lib/date'
import { ref, onMounted } from 'vue'
import { postsApi, type Post } from '@/api/posts'
import { useToastStore } from '@/stores/toast'
import TagList from '@/components/TagList.vue'
import AppIcon from '@/components/AppIcon.vue'
import PostMeta from '@/components/PostMeta.vue'

const drafts  = ref<Post[]>([])
const loading = ref(true)
const error   = ref('')
const busyId  = ref<number | null>(null)

const toasts = useToastStore()
const { t } = useI18n()

async function load() {
  loading.value = true
  try {
    drafts.value = await postsApi.myDrafts()
  } catch (e: any) {
    error.value = errorText(e, t('drafts.load_failed'))
  } finally {
    loading.value = false
  }
}
onMounted(load)

async function publish(p: Post) {
  busyId.value = p.id
  try {
    await postsApi.update(p.id, { draft: false })
    // Drop it locally rather than refetching: the list is short and the
    // round trip would make the row linger visibly after the action.
    drafts.value = drafts.value.filter(d => d.id !== p.id)
    toasts.push(t('post.published'), 'ok')
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    busyId.value = null
  }
}

async function discard(p: Post) {
  if (!confirm(t('drafts.confirm', { title: p.title }))) return
  busyId.value = p.id
  try {
    await postsApi.remove(p.id)
    drafts.value = drafts.value.filter(d => d.id !== p.id)
    toasts.push(t('drafts.deleted'), 'ok')
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    busyId.value = null
  }
}

function when(s: string) { return formatDateTime(s) }
function iso(s: string) { return toIsoDate(s) }
</script>

<template>
  <h1 class="page-title">{{ $t('nav.drafts') }}</h1>

  <template v-if="loading">
    <p class="visually-hidden" role="status">{{ $t('common.loading') }}</p>
    <div v-for="n in 2" :key="n" class="card" aria-hidden="true">
      <div class="skeleton line" style="height: 1.4em; width: 55%;"></div>
      <div class="skeleton line medium"></div>
    </div>
  </template>

  <div v-else-if="error" class="empty-state" role="alert">
    <p class="error">{{ error }}</p>
  </div>

  <div v-else-if="!drafts.length" class="empty-state">
    <p>{{ $t('drafts.empty') }}</p>
    <router-link :to="{ name: 'create-post' }" class="btn">{{ $t('drafts.start') }}</router-link>
  </div>

  <article v-for="d in drafts" :key="d.id" class="card draft">
    <h2 class="draft-title">
      <!-- A draft is only readable by its author, so linking to the post
           route is safe and is where editing will happen. -->
      <router-link :to="{ name: 'post', params: { id: d.id } }">
        {{ d.title || $t('drafts.untitled') }}
      </router-link>
    </h2>

    <PostMeta :reading-minutes="d.reading_minutes" is-draft />

    <p v-if="d.excerpt" class="muted draft-excerpt">{{ d.excerpt }}</p>

    <TagList :tags="d.tags" small />

    <p class="faint draft-when">
      {{ $t('drafts.edited') }}
      <time v-if="iso(d.updated_at)" :datetime="iso(d.updated_at)">{{ when(d.updated_at) }}</time>
    </p>
    <p v-if="d.scheduled_at" class="faint draft-when">
      <AppIcon name="clock" /> {{ $t('drafts.scheduled') }}
      <time :datetime="iso(d.scheduled_at)">{{ when(d.scheduled_at) }}</time>
    </p>

    <div class="row tight">
      <button :disabled="busyId === d.id" @click="publish(d)">
        {{ $t(busyId === d.id ? 'post.publishing' : d.scheduled_at ? 'drafts.now' : 'post.publish') }}
      </button>
      <router-link :to="{ name: 'edit-post', params: { id: d.id } }" class="btn ghost sm">
        <AppIcon name="edit" /> {{ $t('common.edit') }}
      </router-link>
      <button class="ghost sm danger-text" :disabled="busyId === d.id" @click="discard(d)">
        {{ $t('common.delete') }}
      </button>
    </div>
  </article>
</template>

<style scoped>
.draft { display: flex; flex-direction: column; gap: var(--sp-3); }
.draft-title { margin: 0; font-size: var(--step-1); line-height: 1.3; overflow-wrap: anywhere; }
.draft-title a { color: var(--text); }
.draft-title a:hover { color: var(--accent); text-decoration: none; }
.draft-excerpt { margin: 0; }
.draft-when { margin: 0; font-size: var(--step--1); }

.danger-text { color: var(--danger); }
.danger-text:hover { background: var(--danger-soft); color: var(--danger); }
</style>
