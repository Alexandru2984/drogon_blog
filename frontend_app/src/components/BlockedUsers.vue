<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { socialApi, type NotificationActor } from '@/api/social'
import Avatar from '@/components/Avatar.vue'
import BlockButton from '@/components/BlockButton.vue'

const users = ref<NotificationActor[] | null>(null)
onMounted(async () => { users.value = await socialApi.blocks().catch(() => null) })
</script>

<template>
  <section v-if="users" class="card">
    <h2 class="blocked-title">{{ $t('block.title') }}</h2>
    <p v-if="!users.length" class="muted" style="margin: 0;">{{ $t('block.empty') }}</p>
    <ul v-else class="blocked-list">
      <li v-for="u in users" :key="u.id" class="row tight">
        <Avatar size="sm" :image-url="u.profile_image" :username="u.username" />
        <router-link :to="{ name: 'profile', params: { id: u.id } }" class="meta-link">{{ u.username }}</router-link>
        <span class="spacer"></span>
        <BlockButton :user-id="u.id" :username="u.username" blocked
                     @changed="users = users!.filter(o => o.id !== u.id)" />
      </li>
    </ul>
  </section>
</template>

<style scoped>
.blocked-title { font-size: var(--step-1); margin: 0 0 var(--sp-3); }
.blocked-list { list-style: none; margin: 0; padding: 0; }
.blocked-list li { min-height: 3rem; align-items: center; }
</style>
