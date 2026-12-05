import { test, expect } from '@playwright/test'
import { registerAndLogin } from './_helpers'

test('profile mutations containing email and the draft list prohibit storage', async ({ page }) => {
  const user = await registerAndLogin(page)
  const csrf = (await page.context().cookies()).find(cookie => cookie.name === 'csrf_token')!.value
  const response = await page.request.put('/users/profile', {
    headers: { 'X-CSRF-Token': csrf }, data: { bio: 'A private response policy regression.' },
  })
  expect(response.status()).toBe(200)
  expect((await response.json()).user.email).toBe(user.email)
  expect(response.headers()['cache-control']).toBe('private, no-store')
  expect(response.headers().vary).toContain('Cookie')
  const drafts = await page.request.get('/posts/drafts')
  expect(drafts.status()).toBe(200)
  expect(drafts.headers()['cache-control']).toBe('private, no-store')
})
