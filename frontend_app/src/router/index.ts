import { createRouter, createWebHashHistory, type RouteLocationNormalized, type RouteRecordRaw } from 'vue-router'
import { useAuthStore } from '@/stores/auth'

function validPositiveId(to: RouteLocationNormalized) {
  const raw = String(to.params.id ?? '')
  const n = Number(raw)
  if (!/^\d+$/.test(raw) || !Number.isSafeInteger(n) || n < 1) {
    return { name: 'not-found' }
  }
}

const routes: RouteRecordRaw[] = [
  { path: '/',                  name: 'home',          component: () => import('@/views/HomeView.vue'), meta: { titleKey: 'feed.heading' } },
  { path: '/login',             name: 'login',         component: () => import('@/views/LoginView.vue'), meta: { titleKey: 'auth.login_heading' } },
  { path: '/register',          name: 'register',      component: () => import('@/views/RegisterView.vue'), meta: { titleKey: 'auth.register_heading' } },
  { path: '/forgot-password',   name: 'forgot',        component: () => import('@/views/ForgotPasswordView.vue'), meta: { titleKey: 'auth.forgot_heading' } },
  { path: '/reset-password',    name: 'reset',         component: () => import('@/views/ResetPasswordView.vue'), meta: { titleKey: 'pages.reset_password' } },
  { path: '/verify-email',      name: 'verify',        component: () => import('@/views/VerifyEmailView.vue'), meta: { titleKey: 'pages.verify_email' } },
  // `wide` widens the main container to --wide-width: the editor puts the
  // markdown and its preview side by side above 900 px, and two panes do not
  // fit in the 44rem reading measure the rest of the app uses.
  { path: '/posts/new',         name: 'create-post',   component: () => import('@/views/CreatePostView.vue'), meta: { auth: true, wide: true, titleKey: 'nav.new_post' } },
  { path: '/posts/:id/edit',    name: 'edit-post',     component: () => import('@/views/CreatePostView.vue'), beforeEnter: validPositiveId, props: r => ({ editId: Number(r.params.id) }), meta: { auth: true, wide: true, titleKey: 'pages.edit_post' } },
  { path: '/search',            name: 'search',        component: () => import('@/views/SearchView.vue'), meta: { titleKey: 'pages.search' } },
  { path: '/tags',              name: 'tags',          component: () => import('@/views/TagsView.vue'), meta: { titleKey: 'nav.tags' } },
  { path: '/tags/:slug',        name: 'tag',           component: () => import('@/views/TagView.vue'), props: true, meta: { titleKey: 'pages.tag' } },
  // Drafts are the author's own; the auth guard is what keeps the route
  // from rendering an empty list to a signed-out visitor.
  { path: '/drafts',            name: 'drafts',        component: () => import('@/views/DraftsView.vue'), meta: { auth: true, titleKey: 'nav.drafts' } },
  { path: '/bookmarks',         name: 'bookmarks',     component: () => import('@/views/BookmarksView.vue'), meta: { auth: true, titleKey: 'nav.saved' } },
  { path: '/notifications',     name: 'notifications', component: () => import('@/views/NotificationsView.vue'), meta: { auth: true, titleKey: 'nav.notifications' } },
  { path: '/messages',          name: 'messages',      component: () => import('@/views/MessagesView.vue'), meta: { auth: true, titleKey: 'nav.messages' } },
  { path: '/posts/:id',         name: 'post',          component: () => import('@/views/PostView.vue'), beforeEnter: validPositiveId, props: r => ({ id: Number(r.params.id) }), meta: { titleKey: 'pages.post' } },
  { path: '/series/:id',        name: 'series',        component: () => import('@/views/SeriesView.vue'), beforeEnter: validPositiveId, props: r => ({ id: Number(r.params.id) }), meta: { titleKey: 'pages.series' } },
  { path: '/stats',             name: 'stats',         component: () => import('@/views/StatsView.vue'), meta: { auth: true, titleKey: 'nav.stats' } },
  { path: '/profile/:id',       name: 'profile',       component: () => import('@/views/ProfileView.vue'), beforeEnter: validPositiveId, props: r => ({ id: Number(r.params.id) }), meta: { titleKey: 'nav.profile' } },
  { path: '/login/2fa',         name: 'verify-2fa',    component: () => import('@/views/Verify2FAView.vue'), meta: { titleKey: 'pages.verify_2fa' } },
  { path: '/account/security',  name: 'security-2fa',  component: () => import('@/views/Security2FAView.vue'), meta: { auth: true, titleKey: 'pages.account_security' } },
  { path: '/account/data',      name: 'account-data',  component: () => import('@/views/AccountDataView.vue'), meta: { auth: true, titleKey: 'nav.your_data' } },
  // No role check in the guard: the backend answers 404 to non-staff (see
  // helpers/Roles.h), and ModerationView renders that as its own "not for
  // you" state. The nav link is hidden for non-staff, but the route itself
  // relies on the server, not the client, to keep the surface private.
  { path: '/moderation',        name: 'moderation',    component: () => import('@/views/ModerationView.vue'), meta: { auth: true, titleKey: 'nav.moderation' } },
  // A real 404 rather than a redirect to '/'. Silently landing a bad link on
  // the feed makes a broken URL indistinguishable from a working one.
  { path: '/:catchAll(.*)',     name: 'not-found',     component: () => import('@/views/NotFoundView.vue'), meta: { titleKey: 'pages.not_found' } },
]

// Going back returns to where the reader was, but the list they were in has
// to load again first. Gives up after a moment and lands as far as it can.
function tallEnough(top: number): Promise<void> {
  const deadline = performance.now() + 1500
  return new Promise(resolve => {
    const check = () => {
      const reachable = document.documentElement.scrollHeight - window.innerHeight
      if (reachable >= top || performance.now() > deadline) resolve()
      else requestAnimationFrame(check)
    }
    check()
  })
}

export const router = createRouter({
  history: createWebHashHistory(),
  routes,
  async scrollBehavior(to, from, saved) {
    if (saved?.top) {
      await tallEnough(saved.top)
      return { ...saved, behavior: 'instant' }
    }
    if (to.hash) return { el: to.hash, behavior: 'smooth' }
    // Switching a feed tab or filter keeps the controls under the finger.
    if (to.name === 'home' && from.name === 'home') return false
    return { top: 0, behavior: 'instant' }
  },
})

// Wait for the auth store's first /auth/me probe to land before the guard
// decides. main.ts awaits fetchMe via .finally(() => app.mount()), so in
// the happy path `ready` is already true when the guard runs — this is
// just defensive for the rare path where the initial navigation fires
// before fetchMe's microtask completes (observed on page.reload() into a
// `meta.auth` route during e2e). Without it, the guard reads
// `isAuthed=false`, bounces to /login, and the SPA gets stuck even though
// /auth/me would have come back 200.
router.beforeEach(async (to) => {
  if (!to.meta?.auth) return
  const auth = useAuthStore()
  if (!auth.ready) {
    await auth.fetchMe()
  }
  if (!auth.isAuthed) return { name: 'login', query: { next: to.fullPath } }
})
