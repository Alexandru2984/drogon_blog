<script setup lang="ts">
import type { Post } from '@/api/posts'
import { computed } from 'vue'
import TagList from '@/components/TagList.vue'
import PostMeta from '@/components/PostMeta.vue'
import Avatar from '@/components/Avatar.vue'
import AppIcon from '@/components/AppIcon.vue'
import { formatDateShort, isoDate as toIsoDate } from '@/lib/date'

const props = defineProps<{ post: Post; clamp?: boolean; featured?: boolean }>()

// The server-built excerpt has the markdown stripped. Drafts also carry the
// source, which is better than nothing for one written before excerpts were.
const excerpt = computed(() => {
  if (props.post.excerpt) return props.post.excerpt
  const source = props.post.content ?? ''
  return props.clamp && source.length > 280 ? source.slice(0, 280).trimEnd() + '…' : source
})

const formatDate = formatDateShort
const when = computed(() => props.post.published_at ?? props.post.created_at)
const isoDate = computed(() => toIsoDate(when.value))
</script>

<template>
  <article class="post-card" :class="{ 'post-card-featured': featured }">
    <div class="post-card-kicker">
      <time v-if="isoDate" :datetime="isoDate">{{ formatDate(when) }}</time>
      <PostMeta :reading-minutes="post.reading_minutes" :view-count="post.view_count" />
    </div>
    <h2 class="post-card-title"><router-link :to="{ name: 'post', params: { id: post.id } }">{{ post.title }}</router-link></h2>
    <p class="post-content post-card-excerpt">{{ excerpt }}</p>
    <div v-if="post.has_poll || post.tags?.length" class="post-card-labels">
      <span v-if="post.has_poll" class="post-card-poll"><AppIcon name="poll" />{{ $t('poll.label') }}</span>
      <TagList :tags="post.tags" small />
    </div>
    <div class="post-card-bottom">
      <div class="post-card-byline">
        <Avatar size="sm" :image-url="post.author?.profile_image" :username="post.author?.username" />
        <router-link v-if="post.author" :to="{ name: 'profile', params: { id: post.author.id } }" class="post-card-author meta-link">{{ post.author.username }}</router-link>
        <span v-else class="muted">{{ $t('journal.unknown_author') }}</span>
      </div>
      <p v-if="typeof post.likes_count === 'number'" class="post-card-engagement"><span>{{ $t('feed.likes', { count: post.likes_count }, post.likes_count) }}</span><span>{{ $t('feed.comments', { count: post.comment_count ?? 0 }, post.comment_count ?? 0) }}</span></p>
      <router-link :to="{ name: 'post', params: { id: post.id } }" class="link-action post-card-more">{{ $t('journal.read_article') }}</router-link>
    </div>
  </article>
</template>

<style scoped>
.post-card { position: relative; display: flex; flex-direction: column; gap: 1rem; padding-block: 2rem; border-bottom: 1px solid var(--border); }
.post-card-kicker { display: flex; align-items: baseline; flex-wrap: wrap; gap: .5rem 1.25rem; color: var(--text-dim); font-family: var(--font-mono); font-size: .75rem; }
.post-card-kicker :deep(.post-meta) { font-size: .75rem; }
.post-card-title { margin: 0; font-size: clamp(1.7rem, 2.6vw, 2.35rem); line-height: 1.14; letter-spacing: -.035em; font-weight: 400; }
.post-card-title a { color: var(--text); text-decoration-thickness: 1px; text-underline-offset: .15em; }
.post-card-title a:hover { text-decoration: underline; text-decoration-color: var(--accent); }
.post-card-featured { padding-block: 2.5rem; }
.post-card-featured .post-card-title { font-size: clamp(2.2rem, 3.5vw, 3.25rem); line-height: 1.08; letter-spacing: -.04em; max-width: 23ch; }
.post-card-excerpt { margin: 0; color: var(--text-dim); display: -webkit-box; -webkit-line-clamp: 2; line-clamp: 2; -webkit-box-orient: vertical; overflow: hidden; max-width: 65ch; line-height: 1.75; }
.post-card-featured .post-card-excerpt { font-size: 1.0625rem; -webkit-line-clamp: 3; line-clamp: 3; }
.post-card-labels { display: flex; flex-wrap: wrap; align-items: center; gap: .5rem .75rem; }
.post-card-poll { display: inline-flex; align-items: center; gap: .35rem; color: var(--accent); font-size: .8125rem; font-weight: 600; }
.post-card-bottom { display: flex; align-items: center; flex-wrap: wrap; gap: .5rem 1.25rem; margin-top: .25rem; }
.post-card-byline { display: flex; align-items: center; gap: .5rem; min-width: 0; font-size: .8125rem; }
.post-card-author { font-weight: 550; color: var(--text); overflow-wrap: anywhere; }
.post-card-engagement { display: flex; flex-wrap: wrap; gap: .75rem; margin: 0; color: var(--text-dim); font-size: .75rem; }
.post-card-more { margin-left: auto; color: var(--text); font-size: .8125rem; text-decoration: underline; text-decoration-color: var(--accent); text-underline-offset: .3em; font-weight: 500; }
.post-card-more:hover { color: var(--accent); }
@media (max-width: 480px) { .post-card { padding-block: 1.75rem; } .post-card-featured .post-card-title { font-size: 2.1rem; } .post-card-bottom { column-gap: 1rem; } .post-card-engagement { width: 100%; order: 2; } }
</style>
