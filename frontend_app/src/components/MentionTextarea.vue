<script setup lang="ts">
import { nextTick, onBeforeUnmount, ref } from 'vue'
import { usersApi, type UserSummary } from '@/api/users'

// A comment box that completes @names. The list is a convenience only: the
// server resolves mentions itself from the text it receives.
const props = defineProps<{ id: string; rows?: number; placeholder?: string }>()
const model = defineModel<string>({ required: true })

const box = ref<HTMLTextAreaElement | null>(null)
const matches = ref<UserSummary[]>([])
const active = ref(0)
let start = -1
let timer: number | undefined
let request = 0

function close() {
  matches.value = []
  start = -1
  request++
  window.clearTimeout(timer)
}

function onInput() {
  const el = box.value!
  const before = el.value.slice(0, el.selectionStart)
  const m = /(?:^|[^\w-])@([\w-]{1,32})$/.exec(before)
  if (!m) { close(); return }
  start = before.length - m[1].length
  const mine = ++request
  window.clearTimeout(timer)
  timer = window.setTimeout(async () => {
    try {
      const { users } = await usersApi.search(m[1], undefined, 5)
      if (mine !== request) return
      matches.value = users
      active.value = 0
    } catch { if (mine === request) matches.value = [] }
  }, 180)
}

async function pick(user: UserSummary) {
  const el = box.value!
  const end = el.selectionStart
  const at = start
  model.value = `${model.value.slice(0, at)}${user.username} ${model.value.slice(end)}`
  close()
  await nextTick()
  el.focus()
  el.setSelectionRange(at + user.username.length + 1, at + user.username.length + 1)
}

function onKeydown(e: KeyboardEvent) {
  if (!matches.value.length) return
  const n = matches.value.length
  if (e.key === 'ArrowDown') active.value = (active.value + 1) % n
  else if (e.key === 'ArrowUp') active.value = (active.value + n - 1) % n
  else if (e.key === 'Enter' || e.key === 'Tab') void pick(matches.value[active.value])
  else if (e.key === 'Escape') close()
  else return
  e.preventDefault()
}

onBeforeUnmount(close)
defineExpose({ focus: () => box.value?.focus() })
</script>

<template>
  <div class="mention-box">
    <textarea
      :id="props.id"
      ref="box"
      v-model="model"
      :rows="props.rows ?? 3"
      :placeholder="props.placeholder"
      maxlength="2000"
      role="combobox"
      aria-autocomplete="list"
      :aria-expanded="matches.length > 0"
      :aria-controls="`${props.id}-names`"
      :aria-activedescendant="matches.length ? `${props.id}-name-${active}` : undefined"
      @input="onInput"
      @keydown="onKeydown"
      @blur="close"
    ></textarea>
    <ul v-show="matches.length" :id="`${props.id}-names`" class="mention-list" role="listbox"
        :aria-label="$t('comments.mention_list')">
      <li v-for="(u, i) in matches" :id="`${props.id}-name-${i}`" :key="u.id" role="option"
          :aria-selected="i === active" :class="{ active: i === active }"
          @mousedown.prevent="pick(u)">@{{ u.username }}</li>
    </ul>
  </div>
</template>

<style scoped>
.mention-box { position: relative; }
.mention-list {
  position: absolute; z-index: 20; left: 0; right: 0; top: 100%;
  margin: 2px 0 0; padding: .25rem; list-style: none;
  background: var(--bg-elev); border: 1px solid var(--border);
  border-radius: 8px; box-shadow: 0 8px 24px rgb(0 0 0 / .15);
}
.mention-list li { padding: .6rem .7rem; border-radius: 6px; cursor: pointer; }
.mention-list li.active, .mention-list li:hover { background: var(--accent-soft); }
</style>
