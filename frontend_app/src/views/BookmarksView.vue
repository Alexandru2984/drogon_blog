<script setup lang="ts">
import { errorText } from '@/lib/errors'
import { useI18n } from 'vue-i18n'
import { ref, onMounted } from 'vue'
import { socialApi } from '@/api/social'
import type { Post } from '@/api/posts'
import PostCard from '@/components/PostCard.vue'
import PostCardSkeleton from '@/components/PostCardSkeleton.vue'

const posts   = ref<Post[]>([])
const loading = ref(true)
const error   = ref('')
const { t } = useI18n()

onMounted(async () => {
  try {
    posts.value = await socialApi.bookmarks()
  } catch (e: any) {
    error.value = errorText(e, t('common.error_generic'))
  } finally {
    loading.value = false
  }
})
</script>

<template>
  <h1 class="page-title">{{ $t('nav.saved') }}</h1>

  <template v-if="loading">
    <p class="visually-hidden" role="status">{{ $t('common.loading') }}</p>
    <PostCardSkeleton :count="3" />
  </template>

  <div v-else-if="error" class="empty-state" role="alert">
    <p class="error">{{ error }}</p>
  </div>

  <div v-else-if="!posts.length" class="empty-state">
    <p>{{ $t('feed.saved_empty') }}</p>
    <router-link to="/" class="btn ghost">{{ $t('feed.browse_latest') }}</router-link>
  </div>

  <PostCard v-for="p in posts" :key="p.id" :post="p" clamp />
</template>
