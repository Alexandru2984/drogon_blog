import { i18n } from '@/i18n'
import ro from '@/locales/server.ro.json'

// What to tell the reader about a failed request. The API answers in
// English; in Romanian a known answer is translated and an unknown one gives
// way to the caller's own wording, so the two languages never mix.
export function errorText(e: any, fallback: string): string {
  const said = e?.response?.data?.error
  if (typeof said !== 'string' || !said) return fallback
  return i18n.global.locale.value === 'ro' ? (ro as Record<string, string>)[said] ?? fallback : said
}
