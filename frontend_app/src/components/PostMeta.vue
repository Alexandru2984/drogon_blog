<script setup lang="ts">
import { computed } from 'vue'
import { useI18n } from 'vue-i18n'

// The small "5 min read · 128 views" line under a post heading.
//
// Both numbers are optional on purpose: the feed sends them, older cached
// responses and the drafts list may not, and a card that renders "undefined
// min read" is worse than one that renders nothing.
const props = defineProps<{
  readingMinutes?: number
  viewCount?: number
  isDraft?: boolean
}>()
const { t } = useI18n()

const parts = computed(() => {
  const out: string[] = []
  if (props.readingMinutes && props.readingMinutes > 0) {
    out.push(t('post.min_read', { n: props.readingMinutes }))
  }
  // A draft has been read by nobody; showing "0 views" on your own unfinished
  // note is just discouraging.
  if (!props.isDraft && typeof props.viewCount === 'number' && props.viewCount > 0) {
    out.push(t('post.views', { n: props.viewCount }, props.viewCount))
  }
  return out
})
</script>

<template>
  <p v-if="parts.length || isDraft" class="post-meta">
    <span v-if="isDraft" class="badge warn">{{ $t('post.draft') }}</span>
    <span v-for="p in parts" :key="p" class="post-meta-part">{{ p }}</span>
  </p>
</template>

<style scoped>
.post-meta {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 0 0.5em;
  margin: 0;
  color: var(--text-dim);
  font-size: var(--step--1);
}
.post-meta > * + .post-meta-part::before { content: "·" / ""; margin-right: 0.5em; }
</style>
