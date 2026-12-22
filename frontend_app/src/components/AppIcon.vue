<script setup lang="ts">
defineProps<{ name: 'search' | 'menu' | 'home' | 'write' | 'bell' | 'message' | 'user' | 'sun' | 'moon' | 'system' | 'rss' | 'heart' | 'heart-filled' }>()
const paths: Record<string, string> = {
  search: 'm21 21-4.4-4.4M19 11a8 8 0 1 1-16 0 8 8 0 0 1 16 0Z',
  menu: 'M4 7h16M4 12h16M4 17h16',
  home: 'm3 10 9-7 9 7v11h-7v-7h-4v7H3Z',
  write: 'm16 3 5 5-12 12-6 1 1-6ZM13 6l5 5',
  bell: 'M18 8a6 6 0 0 0-12 0c0 7-3 7-3 9h18c0-2-3-2-3-9ZM10 21h4',
  message: 'M21 11a9 9 0 0 1-9 9H3l1.5-5A9 9 0 1 1 21 11ZM8 10h8M8 14h5',
  user: 'M20 21a8 8 0 0 0-16 0M16 7a4 4 0 1 1-8 0 4 4 0 0 1 8 0Z',
  sun: 'M12 2v2M12 20v2M2 12h2M20 12h2M5 5l1.5 1.5M17.5 17.5 19 19M5 19l1.5-1.5M17.5 6.5 19 5M17 12a5 5 0 1 1-10 0 5 5 0 0 1 10 0Z',
  moon: 'M21 13A9 9 0 0 1 11 3a9 9 0 1 0 10 10Z',
  system: 'M3 3h18v14H3ZM8 21h8M12 17v4',
  heart: 'M12 20.5 4.2 12.8a5 5 0 0 1 7.1-7.1l.7.7.7-.7a5 5 0 0 1 7.1 7.1Z',
  'heart-filled': 'M12 20.5 4.2 12.8a5 5 0 0 1 7.1-7.1l.7.7.7-.7a5 5 0 0 1 7.1 7.1Z',
  rss: 'M4 4a16 16 0 0 1 16 16M4 11a9 9 0 0 1 9 9M5 20h.01',
}
</script>

<template>
  <svg class="app-icon" viewBox="0 0 24 24" :fill="name === 'heart-filled' ? 'currentColor' : 'none'" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path :d="paths[name]" /></svg>
</template>

<style scoped>
.app-icon { width: 1.25em; height: 1.25em; flex-shrink: 0; vertical-align: middle; }
</style>
