import { ref } from 'vue'

const open = ref(false)
export function useCommandPalette() { return { open } }
