// Fails when a translation is missing in one language, does not compile, or
// takes different parameters. vue-i18n only reports these when the message is
// rendered, and a syntax error there (a bare "@", for one) blanks the page.
import { readFileSync } from 'node:fs'
import { baseCompile } from '@intlify/message-compiler'

const flat = (node, prefix = '') => Object.entries(node).flatMap(([key, value]) =>
  typeof value === 'object' ? flat(value, `${prefix}${key}.`) : [[prefix + key, value]])
const load = lang => new Map(flat(JSON.parse(
  readFileSync(new URL(`../src/locales/${lang}.json`, import.meta.url), 'utf8'))))
const params = text => [...new Set(text.match(/\{\w+\}/g) ?? [])].sort().join()

const locales = { en: load('en'), ro: load('ro') }
const problems = []
for (const [lang, messages] of Object.entries(locales)) {
  const other = lang === 'en' ? 'ro' : 'en'
  for (const [key, text] of messages) {
    if (!locales[other].has(key)) problems.push(`${other}: missing ${key}`)
    else if (lang === 'en' && params(text) !== params(locales.ro.get(key)))
      problems.push(`${key}: parameters differ between en and ro`)
    baseCompile(text, { onError: e => problems.push(`${lang}: ${key}: ${e.message}`) })
  }
}
if (problems.length) {
  console.error(problems.join('\n'))
  process.exit(1)
}
console.log(`${locales.en.size} messages checked in ${Object.keys(locales).join(' and ')}`)
