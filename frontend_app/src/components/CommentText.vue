<script setup lang="ts">
import { computed } from 'vue'
import type { Comment } from '@/api/comments'

const props = defineProps<{ comment: Comment }>()

interface Part { text: string; userId?: number }

// The server says which names resolved to accounts, so an @word that is not
// a person stays plain text. Rendered as text nodes and links, never as HTML.
const parts = computed<Part[]>(() => {
  const known = new Map(
    (props.comment.mentions ?? []).map(m => [m.username.toLowerCase(), m.id]))
  const out: Part[] = []
  let last = 0
  for (const m of props.comment.content.matchAll(/(?<![\w-])@([\w-]{3,32})/g)) {
    const name = m[1].replace(/-+$/, '')
    const userId = known.get(name.toLowerCase())
    if (userId === undefined) continue
    if (m.index > last) out.push({ text: props.comment.content.slice(last, m.index) })
    out.push({ text: `@${name}`, userId })
    last = m.index + name.length + 1
  }
  out.push({ text: props.comment.content.slice(last) })
  return out
})
</script>

<template>
  <p class="post-content comment-body"><template v-for="(p, i) in parts" :key="i"><router-link
    v-if="p.userId" :to="{ name: 'profile', params: { id: p.userId } }" class="mention">{{ p.text }}</router-link><template v-else>{{ p.text }}</template></template></p>
</template>

<style scoped>
.comment-body { margin: 0 0 var(--sp-2); }
.mention { font-weight: 600; text-decoration: none; }
.mention:hover { text-decoration: underline; }
</style>
