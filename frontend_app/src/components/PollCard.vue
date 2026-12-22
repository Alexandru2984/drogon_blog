<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { computed, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { postsApi, type Poll } from '@/api/posts'
import { useAuthStore } from '@/stores/auth'
import { useToastStore } from '@/stores/toast'
import { formatDateTime } from '@/lib/date'
import AppIcon from '@/components/AppIcon.vue'

const props = defineProps<{ poll: Poll; postId: number; votable: boolean }>()
const emit = defineEmits<{ (e: 'update', poll: Poll): void }>()

const auth = useAuthStore()
const toasts = useToastStore()
const { t } = useI18n()
const busy = ref(false)
const peek = ref(false)

const canVote = computed(() => props.votable && auth.isAuthed && !props.poll.closed)
// Showing the count first would nudge people towards the winner, so it waits
// for a vote, the end of the poll, or an explicit request.
const showResults = computed(() => props.poll.my_vote !== null || props.poll.closed || peek.value)
const lead = computed(() => Math.max(1, ...props.poll.options.map(o => o.votes)))
const share = (votes: number) => props.poll.total ? Math.round((votes / props.poll.total) * 100) : 0

async function vote(optionId: number) {
  if (!canVote.value || busy.value || props.poll.my_vote === optionId) return
  busy.value = true
  try {
    emit('update', await postsApi.vote(props.postId, optionId))
  } catch (e: any) {
    toasts.push(errorText(e, t('common.error_generic')), 'error')
  } finally {
    busy.value = false
  }
}
</script>

<template>
  <section class="poll" :aria-label="$t('poll.label')">
    <p class="poll-kicker"><AppIcon name="poll" />{{ $t('poll.label') }}</p>
    <h2 class="poll-question">{{ poll.question }}</h2>
    <ul class="poll-options">
      <li v-for="o in poll.options" :key="o.id">
        <component :is="canVote ? 'button' : 'div'" :type="canVote ? 'button' : undefined"
          class="poll-option" :class="{ mine: poll.my_vote === o.id, leading: showResults && o.votes === lead }"
          :aria-pressed="canVote ? poll.my_vote === o.id : undefined"
          :aria-disabled="busy || undefined" @click="vote(o.id)">
          <span v-if="showResults" class="poll-bar" :style="{ width: `${share(o.votes)}%` }" aria-hidden="true"></span>
          <span class="poll-label">
            <AppIcon v-if="poll.my_vote === o.id" name="check" />{{ o.label }}
            <span v-if="poll.my_vote === o.id" class="visually-hidden">({{ $t('poll.your_vote') }})</span>
          </span>
          <span v-if="showResults" class="poll-share">{{ share(o.votes) }}%<span class="poll-votes">{{ $t('poll.votes', { n: o.votes }, o.votes) }}</span></span>
        </component>
      </li>
    </ul>
    <p class="poll-foot" aria-live="polite">
      <span>{{ $t('poll.votes', { n: poll.total }, poll.total) }}</span>
      <span v-if="poll.closed">{{ $t('poll.closed') }}</span>
      <span v-else-if="poll.closes_at">{{ $t('poll.closes', { when: formatDateTime(poll.closes_at) }) }}</span>
      <router-link v-if="votable && !auth.isAuthed && !poll.closed" :to="{ name: 'login', query: { next: `/posts/${postId}` } }">{{ $t('poll.login') }}</router-link>
      <span v-else-if="canVote && poll.my_vote !== null">{{ $t('poll.change') }}</span>
      <button v-if="!showResults" type="button" class="quiet sm" @click="peek = true">{{ $t('poll.peek') }}</button>
    </p>
  </section>
</template>

<style scoped>
.poll { margin-block: var(--sp-6); padding: var(--sp-5); border: 1px solid var(--border); border-radius: var(--radius); background: var(--bg-elev); }
.poll-kicker { display: flex; align-items: center; gap: var(--sp-2); margin: 0 0 var(--sp-2); color: var(--accent); font-size: .8125rem; font-weight: 600; }
.poll-question { margin: 0 0 var(--sp-4); font-size: var(--step-1); overflow-wrap: anywhere; }
.poll-options { list-style: none; margin: 0; padding: 0; display: grid; gap: var(--sp-2); }
.poll-option {
  position: relative; display: flex; align-items: center; justify-content: space-between; gap: var(--sp-3);
  width: 100%; min-height: 2.75rem; padding: var(--sp-2) var(--sp-3); overflow: hidden; text-align: left;
  border: 1px solid var(--border); border-radius: var(--radius); background: transparent; color: var(--text);
  font-weight: 500; box-shadow: none; white-space: normal;
}
button.poll-option:hover { border-color: var(--accent); background: transparent; }
.poll-option.mine { border-color: var(--accent); }
.poll-bar { position: absolute; inset: 0 auto 0 0; background: var(--bg-elev2); transition: width 400ms var(--ease); }
.leading .poll-bar { background: var(--accent-soft); }
.poll-label { position: relative; min-width: 0; overflow-wrap: anywhere; }
.poll-label .app-icon { margin-right: var(--sp-2); color: var(--accent); }
.poll-share { position: relative; flex: none; font-variant-numeric: tabular-nums; text-align: right; }
.poll-votes { display: inline-block; min-width: 5.5em; margin-left: var(--sp-2); color: var(--text-dim); font-size: .8125rem; font-weight: 400; }
.poll-foot { display: flex; flex-wrap: wrap; align-items: center; gap: var(--sp-1) var(--sp-4); margin: var(--sp-3) 0 0; color: var(--text-dim); font-size: .875rem; }
.poll-foot button { margin-left: auto; }
@media (max-width: 480px) { .poll { padding: var(--sp-4); } .poll-votes { display: none; } }
@media (prefers-reduced-motion: reduce) { .poll-bar { transition: none; } }
</style>
