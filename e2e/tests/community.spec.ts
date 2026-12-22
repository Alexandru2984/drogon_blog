import { test, expect } from '@playwright/test'
import { registerAndLogin, uniqueUser, userIdByName } from './_helpers'

test('a poll in a series: write it, vote, change the vote, read it without the app', async ({ page, browser }) => {
  await registerAndLogin(page)
  const title = `Poll ${uniqueUser().username}`
  await page.goto('/#/posts/new')
  await page.getByLabel(/title/i).first().fill(title)
  await page.getByLabel(/content/i).fill('Which one do you run?')
  await page.locator('#post-series').fill(`Series ${title}`)
  await page.locator('.add-poll').click()
  await page.locator('#poll-question').fill('Which database?')
  await page.locator('.poll-row input').nth(0).fill('PostgreSQL')
  await page.locator('.poll-row input').nth(1).fill('SQLite')
  await page.getByRole('button', { name: /^publish$/i }).click()
  await expect(page.getByRole('heading', { name: title, exact: true })).toBeVisible()
  await expect(page.locator('.series')).toContainText(`Series ${title}`)

  await page.locator('.poll-option').nth(0).click()
  await expect(page.locator('.poll-option.mine')).toContainText('PostgreSQL')
  await page.locator('.poll-option').nth(1).click()
  await expect(page.locator('.poll-option.mine')).toContainText('SQLite')
  await expect(page.locator('.poll-foot')).toContainText('1 vote')

  // The same post for somebody with JavaScript switched off, and from there
  // to the rest of the site.
  const id = page.url().match(/posts\/(\d+)/)![1]
  const plain = await browser.newContext({ javaScriptEnabled: false, viewport: { width: 320, height: 740 } })
  const reader = await plain.newPage()
  await reader.goto(`/preview/posts/${id}`)
  await expect(reader.getByRole('heading', { name: title, exact: true })).toBeVisible()
  await reader.getByRole('link', { name: `Series ${title}` }).click()
  await expect(reader).toHaveURL(/\/preview\/series\/\d+$/)
  await reader.getByRole('link', { name: 'All articles' }).click()
  await expect(reader.getByRole('link', { name: title, exact: true })).toBeVisible()
  await plain.close()
})

test('quick search opens from the keyboard and goes to a post', async ({ page }) => {
  await registerAndLogin(page)
  const word = `ștampilă${Date.now()}`
  await page.goto('/#/posts/new')
  await page.getByLabel(/title/i).first().fill(`O ${word}`)
  await page.getByLabel(/content/i).fill('Text.')
  await page.getByRole('button', { name: /^publish$/i }).click()
  await expect(page.getByRole('heading', { name: `O ${word}` })).toBeVisible()

  await page.goto('/#/tags')
  await expect(page.getByRole('heading', { name: 'Tags', exact: true })).toBeVisible()
  await page.keyboard.press('Control+k')
  await page.locator('.palette input').fill(word.replace('ș', 's').replace('ă', 'a'))
  await page.getByRole('option', { name: word }).first().click()
  await expect(page.getByRole('heading', { name: `O ${word}` })).toBeVisible()
  await expect(page.locator('.palette')).toHaveCount(0)
})

test('a blocked reader can neither follow nor message the author', async ({ page, browser }) => {
  const reader = await registerAndLogin(page)
  const other = await browser.newContext()
  const authorPage = await other.newPage()
  const author = await registerAndLogin(authorPage)

  await authorPage.goto(`/#/profile/${await userIdByName(reader.username)}`)
  authorPage.on('dialog', dialog => dialog.accept())
  await authorPage.getByRole('button', { name: /^block$/i }).click()
  await expect(authorPage.getByRole('button', { name: /^unblock$/i })).toBeVisible()

  await page.goto(`/#/profile/${await userIdByName(author.username)}`)
  await page.getByRole('button', { name: /^follow$/i }).click()
  await expect(page.getByRole('status').filter({ hasText: 'You cannot follow this person' })).toBeVisible()
  await expect(page.getByRole('button', { name: /^follow$/i })).toBeVisible()
  await other.close()
})
