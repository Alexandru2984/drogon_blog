import { test, expect } from '@playwright/test'
import { registerAndLogin } from './_helpers'

test('CSRF cookie and header must belong to the authenticated session', async ({ page, browser, baseURL }) => {
  await registerAndLogin(page)
  const cookies = await page.context().cookies()
  const csrf = cookies.find(cookie => cookie.name === 'csrf_token')!
  const foreign = await browser.newContext({ baseURL })
  try {
    const otherPage = await foreign.newPage()
    await registerAndLogin(otherPage)
    const otherCsrf = (await foreign.cookies()).find(cookie => cookie.name === 'csrf_token')!
    expect(otherCsrf.value).not.toBe(csrf.value)

    // Keep the victim's session, but inject another real session's token into
    // both attacker-controlled inputs. Double-submit equality alone accepts it.
    await page.context().addCookies([{ ...csrf, value: otherCsrf.value }])
    const forged = await page.request.put('/users/profile', {
      headers: { 'X-CSRF-Token': otherCsrf.value }, data: { bio: 'forged update' },
    })
    expect(forged.status()).toBe(403)
    expect(forged.headers()['cache-control']).toBe('private, no-store')

    await page.context().addCookies([csrf])
    const valid = await page.request.put('/users/profile', {
      headers: { 'X-CSRF-Token': csrf.value }, data: { bio: 'legitimate update' },
    })
    expect(valid.status()).toBe(200)
    expect((await valid.json()).user.bio).toBe('legitimate update')
  } finally {
    await foreign.close()
  }
})

test('invented matching CSRF cookie/header does not create authorization', async ({ request }) => {
  const response = await request.post('/auth/logout', {
    headers: { Cookie: 'csrf_token=invented-token', 'X-CSRF-Token': 'invented-token' },
  })
  expect(response.status()).toBe(403)
})

test('conditional draft responses retain the storage prohibition', async ({ page }) => {
  await registerAndLogin(page)
  const csrf = (await page.context().cookies()).find(cookie => cookie.name === 'csrf_token')!.value
  const created = await page.request.post('/posts', {
    headers: { 'X-CSRF-Token': csrf },
    data: { title: 'Private conditional draft', content: 'Unpublished content.', draft: true },
  })
  expect(created.status()).toBe(201)
  const { post } = await created.json()
  const first = await page.request.get(`/posts/${post.id}`)
  expect(first.headers()['cache-control']).toBe('private, no-store')
  expect(first.headers().etag).toBeTruthy()
  const conditional = await page.request.get(`/posts/${post.id}`, {
    headers: { 'If-None-Match': first.headers().etag },
  })
  expect(conditional.status()).toBe(304)
  expect(conditional.headers()['cache-control']).toBe('private, no-store')
  expect(conditional.headers().vary).toContain('Cookie')
})

test('pre-authentication browser writes reject foreign and sibling origins', async ({ request }) => {
  for (const [origin, site] of [['https://evil.example', 'cross-site'], ['https://sibling.example', 'same-site']]) {
    const response = await request.post('/auth/login', {
      headers: { Origin: origin, 'Sec-Fetch-Site': site },
      data: { username: 'nobody', password: 'no-password' },
    })
    expect(response.status()).toBe(403)
    expect(response.headers()['cache-control']).toBe('private, no-store')
    expect(response.headers()['content-security-policy']).toContain("frame-ancestors 'none'")
  }
})

test('hostile Markdown stays inert in interactive and canonical articles', async ({ page }) => {
  await registerAndLogin(page)
  const csrf = (await page.context().cookies()).find(cookie => cookie.name === 'csrf_token')!.value
  const response = await page.request.post('/posts', {
    headers: { 'X-CSRF-Token': csrf },
    data: {
      title: 'Markdown security regression',
      content: '<script>window.__securityProbe = true</script>\n\n<img src=x onerror="window.__securityProbe=true">\n\n[unsafe](javascript:window.__securityProbe=true)\n\n<iframe src="https://evil.example"></iframe>',
    },
  })
  expect(response.status()).toBe(201)
  const { post } = await response.json()
  for (const url of [`/#/posts/${post.id}`, `/preview/posts/${post.id}`]) {
    await page.goto(url)
    await expect(page.getByRole('heading', { name: 'Markdown security regression', level: 1, exact: true })).toBeVisible()
    const body = page.locator(url.startsWith('/#') ? '.post-body' : 'main')
    await expect(body).toBeVisible()
    expect(await body.locator('script, iframe, [onerror], [onload], a[href^="javascript:"]').count()).toBe(0)
    expect(await page.evaluate(() => (window as any).__securityProbe)).toBeUndefined()
  }
})

test('deep WebSocket JSON closes only the offending connection', async ({ page }) => {
  await registerAndLogin(page)
  const result = await page.evaluate(() => new Promise<{ code: number; bytes: number }>((resolve, reject) => {
    const socket = new WebSocket(`${location.protocol === 'https:' ? 'wss:' : 'ws:'}//${location.host}/ws/messages`)
    const timer = setTimeout(() => { socket.close(); reject(new Error('No policy close for deeply nested JSON')) }, 5_000)
    const payload = '{"type":' + '['.repeat(1001) + '0' + ']'.repeat(1001) + '}'
    socket.onopen = () => socket.send(payload)
    socket.onclose = event => { clearTimeout(timer); resolve({ code: event.code, bytes: payload.length }) }
    socket.onerror = () => { clearTimeout(timer); reject(new Error('WebSocket failed')) }
  }))
  expect(result.bytes).toBeLessThan(2048)
  expect(result.code).toBe(1008)
  expect((await page.request.get('/readyz')).status()).toBe(200)
  expect((await page.request.get('/auth/me')).status()).toBe(200)
})
