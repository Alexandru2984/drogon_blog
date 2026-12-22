<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { ref, onMounted, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { socialApi, type FollowStats } from '@/api/social'
import BlockButton from '@/components/BlockButton.vue'
import { useAuthStore } from '@/stores/auth'
import { useToastStore } from '@/stores/toast'

const props = defineProps<{ userId: number; username: string }>()

const auth   = useAuthStore()
const toasts = useToastStore()
const { t } = useI18n()

const stats     = ref<FollowStats | null>(null)
const busy      = ref(false)
const isMe      = ref(false)

async function load() {
  isMe.value = auth.isAuthed && auth.user!.id === props.userId
  try {
    stats.value = await socialApi.followStats(props.userId)
  } catch {
    // The counts are supporting information; a profile that renders without
    // them is better than a profile that fails to render.
    stats.value = null
  }
}

onMounted(load)
watch(() => props.userId, load)

async function toggle() {
  if (!auth.isAuthed || busy.value || !stats.value) return
  const was = stats.value.is_following
  busy.value = true
  // Optimistic, including the count, so the number does not sit still for a
  // round trip after the button has visibly changed.
  stats.value.is_following = !was
  stats.value.followers += was ? -1 : 1
  try {
    if (was) await socialApi.unfollow(props.userId)
    else     await socialApi.follow(props.userId)
  } catch (e: any) {
    stats.value.is_following = was
    stats.value.followers += was ? 1 : -1
    toasts.push(errorText(e, t('profile.follow_failed')), 'error')
  } finally {
    busy.value = false
  }
}
</script>

<template>
  <div v-if="stats" class="follow">
    <button
      v-if="auth.isAuthed && !isMe && !stats.is_blocked"
      :class="stats.is_following ? 'ghost' : ''"
      :disabled="busy"
      :aria-pressed="stats.is_following"
      @click="toggle"
    >
      {{ $t(stats.is_following ? 'profile.following' : 'profile.follow') }}
    </button>

    <p class="muted follow-counts">
      <!-- Counts are public and worth showing to a signed-out reader too;
           only the button needs an account. -->
      {{ $t('profile.followers', { n: stats.followers }, stats.followers) }}
      <span aria-hidden="true"> · </span>
      {{ $t('profile.following_count', { n: stats.following }) }}
    </p>
    <BlockButton v-if="auth.isAuthed && !isMe" :user-id="userId" :username="username"
                 :blocked="stats.is_blocked" @changed="load" />
  </div>
</template>

<style scoped>
/* Lays its parts out in the parent row, next to whatever else is there. */
.follow { display: contents; }
.follow-counts { margin: 0; }
</style>
