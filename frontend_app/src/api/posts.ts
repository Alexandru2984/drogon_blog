import { api } from './client'

export interface PostAuthor {
  id: number
  username: string
  profile_image?: string
}

export interface Tag {
  slug:  string    // normalised identifier, what the URL carries
  label: string    // what the first author to use it typed, for display
}

export interface PollOption { id: number; label: string; votes: number }

export interface Poll {
  id: number
  question: string
  closes_at: string | null
  closed: boolean
  my_vote: number | null      // option id; null for anonymous readers
  total: number
  options: PollOption[]
}

export interface PostSeries {
  id: number
  title: string
  posts: { id: number; title: string }[]   // in reading order, this post included
}

export interface SeriesPage {
  id: number
  title: string
  author: PostAuthor
  posts: Post[]
}

export interface PollInput { question: string; options: string[]; closes_at: string | null }

// Leaving `poll` or `series` out keeps what is stored. `poll: null` and
// `series: ''` remove it.
export interface PostPayload {
  title?: string
  content?: string
  tags?: string[]
  draft?: boolean
  publish_at?: string | null
  poll?: PollInput | null
  series?: string
}

export interface Revision { id: number; title: string; length: number; created_at: string }

export interface Post {
  id: number
  title: string
  content?: string            // raw markdown; single-post and drafts endpoints only
  content_html?: string       // sanitized HTML rendered server-side (cmark-gfm SAFE)
  created_at: string
  updated_at: string
  // Null while a post is a draft. `is_draft` is only sent on the single-post
  // and drafts endpoints; the feed never contains drafts, so its absence
  // there is not a missing field.
  published_at?: string | null
  is_draft?: boolean
  // Set on a scheduled draft (via /posts/drafts and the create response): the
  // future time the scheduler will publish it at.
  scheduled_at?: string | null
  reading_minutes?: number
  likes_count?: number
  comment_count?: number
  view_count?: number
  excerpt?: string
  tags?: Tag[]
  // The viewer's own saved state, sent on the single-post endpoint only.
  bookmarked?: boolean
  has_poll?: boolean          // listings only; the single post carries `poll`
  poll?: Poll
  series?: PostSeries
  author?: PostAuthor
}

export interface TagSummary extends Tag {
  count: number
}

// A post surfaced by /posts/{id}/related, plus how many tags it has in
// common with the one being read — the reason it is being suggested.
export interface RelatedPost extends Post {
  shared_tags: number
}

export interface PreviewResult {
  content_html:    string
  reading_minutes: number
  excerpt:         string
}

export interface FeedPage {
  posts:       Post[]
  next_cursor: number | null
}

export interface SearchHit {
  id: number
  title: string
  snippet: string          // HTML; contains <mark>…</mark> highlights
  rank: number
  created_at: string
  updated_at: string
  author?: PostAuthor
}

export interface SearchResponse {
  query: string
  count: number
  posts: SearchHit[]
}

export interface DiscoveryOptions {
  sort?: 'latest' | 'popular' | 'discussed'
  period?: 'all' | 'week' | 'month'
  tag?: string
  max_minutes?: number
  offset?: number
  limit?: number
}

export const postsApi = {
  discover(opts: DiscoveryOptions = {}, signal?: AbortSignal) {
    return api.get<{ posts: Post[]; next_offset: number | null }>(
      '/posts/discover', { params: opts, signal }).then(r => r.data)
  },
  list(opts: { before?: number; limit?: number } = {}) {
    const params: Record<string, string> = {}
    if (opts.before) params.before = String(opts.before)
    if (opts.limit)  params.limit  = String(opts.limit)
    return api.get<FeedPage>('/posts', { params }).then(r => r.data)
  },
  search(q: string) {
    return api.get<SearchResponse>('/posts/search', { params: { q } }).then(r => r.data)
  },
  byUser(userId: number) {
    return api.get<{ posts: Post[] }>(`/posts/user/${userId}`).then(r => r.data.posts)
  },
  byUserPage(userId: number, opts: { before?: number; limit?: number } = {}) {
    const params: Record<string, string> = {}
    if (opts.before) params.before = String(opts.before)
    if (opts.limit)  params.limit  = String(opts.limit)
    return api.get<FeedPage>(`/posts/user/${userId}`, { params }).then(r => r.data)
  },
  listTags() {
    return api.get<{ tags: TagSummary[] }>('/tags').then(r => r.data.tags)
  },
  byTag(slug: string, limit = 50) {
    return api
      .get<{ tag: string; count: number; posts: Post[] }>(
        `/tags/${encodeURIComponent(slug)}/posts`, { params: { limit } })
      .then(r => r.data)
  },
  myDrafts() {
    return api.get<{ posts: Post[] }>('/posts/drafts').then(r => r.data.posts)
  },
  get(id: number) {
    return api.get<Post>(`/posts/${id}`).then(r => r.data)
  },
  related(id: number) {
    return api.get<{ posts: RelatedPost[] }>(`/posts/${id}/related`).then(r => r.data.posts)
  },
  // Render markdown through the same cmark-gfm pipeline that publishing
  // uses, so the preview is what the post will be rather than a lookalike
  // produced by a second renderer. Server-side and rate-limited; the caller
  // is expected to debounce.
  preview(content: string, signal?: AbortSignal) {
    return api
      .post<PreviewResult>('/posts/preview', { content }, { signal })
      .then(r => r.data)
  },
  random() {
    return api.get<{ id: number }>('/posts/random').then(r => r.data.id)
  },
  vote(id: number, optionId: number) {
    return api.post<{ poll: Poll }>(`/posts/${id}/poll/vote`, { option_id: optionId }).then(r => r.data.poll)
  },
  series(id: number) {
    return api.get<SeriesPage>(`/series/${id}`).then(r => r.data)
  },
  mySeries() {
    return api.get<{ series: { id: number; title: string; posts: number }[] }>('/account/series')
      .then(r => r.data.series)
  },
  revisions(id: number) {
    return api.get<{ revisions: Revision[] }>(`/posts/${id}/revisions`).then(r => r.data.revisions)
  },
  revision(id: number, revisionId: number) {
    return api.get<{ id: number; title: string; content: string; created_at: string }>(
      `/posts/${id}/revisions/${revisionId}`).then(r => r.data)
  },
  create(payload: PostPayload & { title: string; content: string }) {
    return api.post('/posts', payload).then(r => r.data)
  },
  // Upload an inline image; returns a same-origin URL to embed as Markdown
  // (![alt](url)). The server re-encodes to JPEG, strips EXIF and bounds the
  // dimensions, so the returned asset is a safe same-origin image.
  uploadImage(file: File) {
    const fd = new FormData()
    fd.append('image', file)
    return api
      .post<{ url: string }>('/posts/images', fd, {
        headers: { 'Content-Type': 'multipart/form-data' },
      })
      .then(r => r.data.url)
  },
  // Omitting `tags` leaves them untouched; passing an empty array clears
  // them. Omitting `draft` leaves the published state alone. `publish_at`:
  // an ISO instant schedules the post (and makes it a draft until then);
  // null clears an existing schedule.
  update(id: number, payload: PostPayload) {
    return api.put<{ message: string; post: Post }>(`/posts/${id}`, payload).then(r => r.data)
  },
  remove(id: number) {
    return api.delete(`/posts/${id}`).then(r => r.data)
  },
  like(id: number) {
    return api.post(`/posts/${id}/like`).then(r => r.data)
  },
  unlike(id: number) {
    return api.delete(`/posts/${id}/like`).then(r => r.data)
  },
  likesCount(id: number) {
    // `liked` is the viewer's own state; always false for anonymous readers.
    return api
      .get<{ post_id: number; likes_count: number; liked: boolean }>(`/posts/${id}/likes`)
      .then(r => r.data)
  },
}
