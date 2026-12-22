import { ref } from 'vue'

// How far the reader got in recent articles, so the home page can offer to
// continue. Kept on this device only and cleared on logout.
export interface ReadingEntry { id: number; title: string; percent: number; at: number }

const KEY = 'blog:reading'
const MAX = 30

function readStored(): ReadingEntry[] {
  try {
    const raw = JSON.parse(localStorage.getItem(KEY) ?? '[]')
    return Array.isArray(raw)
      ? raw.filter(e => Number.isInteger(e?.id) && typeof e?.title === 'string' && Number.isFinite(e?.percent))
      : []
  } catch { return [] }
}

const entries = ref<ReadingEntry[]>(readStored())

function save(next: ReadingEntry[]) {
  entries.value = next
  try {
    if (next.length) localStorage.setItem(KEY, JSON.stringify(next))
    else localStorage.removeItem(KEY)
  } catch { /* private mode: remembered until the tab closes */ }
}

export function useReadingHistory() {
  return {
    entries,
    record(id: number, title: string, percent: number) {
      save([{ id, title, percent, at: Date.now() }, ...entries.value.filter(e => e.id !== id)].slice(0, MAX))
    },
    forget(id: number) { save(entries.value.filter(e => e.id !== id)) },
    clear() { save([]) },
    percentOf(id: number) { return entries.value.find(e => e.id === id)?.percent ?? 0 },
  }
}
