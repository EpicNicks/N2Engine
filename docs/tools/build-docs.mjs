#!/usr/bin/env node
// Generates the parts of every docs page that come from one source instead of being copied by hand (issue #524).
//
//   node docs/tools/build-docs.mjs          rewrites the generated parts of every docs/**/*.html
//   node docs/tools/build-docs.mjs --check  exits 1 when a page is not what the generator makes (and says which)
//
// docs/nav.json is the table of contents: sections, each with pages (file and title). Add a page there and run this; no page
// is edited by hand to add a link. What is generated, in every page and in _template.html:
//
//   - the left sidebar (from `<aside class="sidebar">` to `</aside>`), with aria-current on the page's own entry and only
//     that entry's section unfolded;
//   - the trail above the title (Docs > section > page), and the read time under it;
//   - the right-hand "On this page" outline, from the page's h2 and h3 headings that have an id (it replaces the hand-written
//     `<div class="toc">` box, which the generator removes);
//   - the previous and next page (in nav.json's order), "Report a problem with this page" and "Back to top".
//
// All but the sidebar sit between `<!--gen:NAME-->` and `<!--/gen:NAME-->` comments; the generator replaces what is between
// them and, when a page has none yet, inserts them (trail and read time around the first h1, the footer before the end of
// `<div class="content">`, the outline after `</main>`). Page prose is never touched, and each file keeps its own line
// endings. A page not listed in nav.json (the hardware checklists) gets the sidebar, the outline and the footer's feedback
// links, but no marked entry, no pager and a trail without a section.
// It also writes docs/llms.txt, the same table of contents for AI agents: one line per page, with its absolute address and the
// first sentence of its lead (https://llmstxt.org).
//
// Plain Node 16 or later, no npm packages. Run build-search-index.mjs after it (the search ignores every generated region).
import { readFileSync, writeFileSync, readdirSync } from "node:fs"
import { dirname, join, posix } from "node:path"
import { fileURLToPath } from "node:url"

const docs = join(dirname(fileURLToPath(import.meta.url)), "..")
const Repository = "https://github.com/EpicNicks/N2Engine"
const Site = "https://n2engine-docs.vercel.app"
const ApiFile = "https://raw.githubusercontent.com/EpicNicks/N2Engine/master/engine/src/scripting/bindings/engine-api.lua"
const WordsPerMinute = 200
const escapeHtml = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")

/** The link from page `from` to page `to` (both file names relative to docs/): "b.html", or "../b.html" from a folder */
export function hrefTo(from, to) {
  return posix.relative(posix.dirname(from), to) || posix.basename(to)
}

/** Every page under docs/, as a "/"-separated name relative to it ("index.html", "editor/manual.html") */
export function pageFiles(dir = docs, prefix = "") {
  const found = []
  for (const entry of readdirSync(dir, { withFileTypes: true })) {
    if (entry.isDirectory()) found.push(...pageFiles(join(dir, entry.name), `${prefix}${entry.name}/`))
    else if (entry.name.endsWith(".html")) found.push(prefix + entry.name)
  }
  return found.sort()
}

export function readNav() {
  const nav = JSON.parse(readFileSync(join(docs, "nav.json"), "utf8"))
  const seen = new Set()
  for (const section of nav.sections) {
    if (typeof section.title !== "string" || !Array.isArray(section.pages)) throw new Error("nav.json: every section needs a title and pages")
    for (const page of section.pages) {
      if (typeof page.file !== "string" || typeof page.title !== "string") throw new Error("nav.json: every page needs a file and a title")
      if (seen.has(page.file)) throw new Error(`nav.json: ${page.file} is listed twice`)
      seen.add(page.file)
    }
  }
  return nav
}

/** The sidebar for `current` (a page file name, or null for none), with LF line ends */
export function sidebarFor(nav, current) {
  const home = hrefTo(current ?? "index.html", "index.html")
  const lines = ['<aside class="sidebar">', `<a class="brand" href="${home}">N2Engine</a>`, '<p class="brand-sub">Behaviour reference</p>', '<nav aria-label="Documentation">']
  // The section of the current page is open and the others fold away; a page that is in no section shows them all
  const listed = nav.sections.some((s) => s.pages.some((p) => p.file === current))
  for (const section of nav.sections) {
    const open = !listed || section.pages.some((p) => p.file === current) ? " open" : ""
    lines.push(`<details class="nav-section"${open}>`, `<summary><h2>${escapeHtml(section.title)}</h2></summary>`, "<ul>")
    for (const page of section.pages) {
      const here = page.file === current ? ' aria-current="page"' : ""
      lines.push(`<li><a href="${hrefTo(current ?? "index.html", page.file)}"${here}>${escapeHtml(page.title)}</a></li>`)
    }
    lines.push("</ul>", "</details>")
  }
  lines.push("</nav>", "</aside>")
  return lines.join("\n")
}

const Sidebar = /<aside class="sidebar">[\s\S]*?<\/aside>/
const Regions = /<!--gen:(\w+)-->[\s\S]*?<!--\/gen:\1-->\n?/g
const LegacyToc = /<div class="toc">[\s\S]*?<\/div>\n*/

const region = (name, body) => `<!--gen:${name}-->\n${body}\n<!--/gen:${name}-->\n`
const textOf = (html) => html.replace(/<[^>]*>/g, "").replace(/\s+/g, " ").trim()

/** The page's entry in nav.json: { section, page, index in the flat order } or null */
function findInNav(nav, file) {
  let index = 0
  for (const section of nav.sections) {
    for (const page of section.pages) {
      if (page.file === file) return { section, page, index }
      index++
    }
  }
  return null
}

const flatPages = (nav) => nav.sections.flatMap((s) => s.pages)

/** The h2 and h3 headings with an id, in order: [{ level, id, text }] (text keeps its entities, loses its tags and its PR badges) */
export function headingsOf(html) {
  const headings = []
  for (const m of html.matchAll(/<h([23])\b([^>]*)>([\s\S]*?)<\/h\1>/gi)) {
    const id = /\bid="([^"]+)"/.exec(m[2])
    if (id) headings.push({ level: Number(m[1]), id: id[1], text: textOf(m[3].replace(/<span class="badge">[\s\S]*?<\/span>/g, "")) })
  }
  return headings
}

/** Whole minutes to read `html`'s text at 200 words a minute, at least 1 */
export function readMinutes(html) {
  const text = html.replace(/<!--[\s\S]*?-->/g, " ").replace(/<(script|style)\b[\s\S]*?<\/\1>/gi, " ")
  const words = textOf(text).split(" ").filter(Boolean).length
  return Math.max(1, Math.ceil(words / WordsPerMinute))
}

function outlineHtml(headings) {
  if (headings.length === 0) return ""
  const lines = ['<aside class="outline" aria-label="On this page">', '<details class="outline-details" open>', '<summary class="outline-title">On this page</summary>', "<ol>"]
  let open = false // inside an h2's nested list
  headings.forEach((h, i) => {
    const link = `<a href="#${h.id}">${h.text}</a>`
    if (h.level === 3 && i > 0) {
      if (!open) {
        lines[lines.length - 1] = lines[lines.length - 1].replace(/<\/li>$/, "")
        lines.push("<ol>")
        open = true
      }
      lines.push(`<li class="outline-sub">${link}</li>`)
      return
    }
    if (open) {
      lines.push("</ol>", "</li>")
      open = false
    }
    lines.push(`<li>${link}</li>`)
  })
  if (open) lines.push("</ol>", "</li>")
  lines.push("</ol>", "</details>", "</aside>")
  return lines.join("\n")
}

function trailHtml(nav, file, title) {
  const found = findInNav(nav, file)
  const items = [`<li><a href="${hrefTo(file, "index.html")}">Docs</a></li>`]
  if (found) items.push(`<li>${escapeHtml(found.section.title)}</li>`)
  items.push(`<li aria-current="page">${escapeHtml(title)}</li>`)
  return `<nav class="trail" aria-label="Breadcrumb"><ol>${items.join("")}</ol></nav>`
}

function footerHtml(nav, file, title) {
  const found = findInNav(nav, file)
  const lines = []
  if (found) {
    const pages = flatPages(nav)
    const prev = pages[found.index - 1]
    const next = pages[found.index + 1]
    lines.push('<nav class="pager" aria-label="Previous and next page">')
    lines.push(prev ? `<a class="pager-prev" rel="prev" href="${hrefTo(file, prev.file)}"><span>Previous</span>${escapeHtml(prev.title)}</a>` : "<span></span>")
    lines.push(next ? `<a class="pager-next" rel="next" href="${hrefTo(file, next.file)}"><span>Next</span>${escapeHtml(next.title)}</a>` : "<span></span>")
    lines.push("</nav>")
  }
  const issue = `${Repository}/issues/new?title=${encodeURIComponent(`Docs: ${title}`)}&body=${encodeURIComponent(`Page: ${file}\n\n`)}`
  lines.push(`<p class="feedback"><a href="${escapeHtml(issue)}">Report a problem with this page</a> <span aria-hidden="true">·</span> <a href="#main">Back to top</a></p>`)
  return lines.join("\n")
}

const Entities = { "&lt;": "<", "&gt;": ">", "&amp;": "&", "&quot;": '"', "&nbsp;": " ", "&rsquo;": "’", "&mdash;": "—", "&ndash;": "–", "&minus;": "−" }

/** The first sentence of a page's lead paragraph as plain text; "" when it has none */
export function leadSentence(html) {
  const lead = /<p class="lead">([\s\S]*?)<\/p>/.exec(html)
  if (!lead) return ""
  const text = textOf(lead[1].replace(/<span class="badge">[\s\S]*?<\/span>/g, "")).replace(/&\w+;/g, (e) => Entities[e] ?? e)
  // A full stop inside a name ("Box2D v3.", ".n2shader") ends no sentence: only one before a space and a capital does
  const end = /[.!?](?= [A-Z])/.exec(text)
  return end ? text.slice(0, end.index + 1) : text
}

/** docs/llms.txt: every page of `nav`, with `read(file)` giving its HTML */
export function llmsText(nav, read) {
  const lines = [
    "# N2Engine",
    "",
    "> A C++23 game engine with a GameObject and component model, Lua scripting, physics, netcode and an editor. These pages describe how it behaves: guarantees, order, limits and errors.",
    "",
    "Scripts are Lua 5.4 files. The whole script API, as annotated declarations, is one file: see the first link.",
    "",
    "## Script API",
    "",
    `- [engine-api.lua](${ApiFile}): Every class, function and constant a game script can use, with types and comments.`,
  ]
  for (const section of nav.sections) {
    lines.push("", `## ${section.title}`, "")
    for (const page of section.pages) {
      const sentence = leadSentence(read(page.file))
      // The site serves pages without ".html" (cleanUrls)
      const address = page.file === "index.html" ? `${Site}/` : `${Site}/${page.file.replace(/\.html$/, "")}`
      lines.push(`- [${page.title}](${address})${sentence ? `: ${sentence}` : ""}`)
    }
  }
  return lines.join("\n") + "\n"
}

/** What `html` becomes with every generated part made again; null when it has no sidebar or no main */
export function generatePage(html, nav, file) {
  const crlf = html.includes("\r\n")
  let page = html.replace(/\r\n/g, "\n")
  if (!Sidebar.test(page) || !/<main\b/.test(page) || !/<\/main>/.test(page)) return null
  page = page.replace(Sidebar, () => sidebarFor(nav, file))
  page = page.replace(LegacyToc, "").replace(Regions, "")

  const h1 = /<h1\b[^>]*>([\s\S]*?)<\/h1>/.exec(page)
  const found = findInNav(nav, file)
  const title = found ? found.page.title : h1 ? textOf(h1[1]).replace(/&amp;/g, "&") : file
  const content = page.slice(page.indexOf("<main"), page.lastIndexOf("</main>"))
  const minutes = readMinutes(content)

  // Trail before the first h1, read time after it
  if (h1) {
    page = page.replace(h1[0], () => `${region("trail", trailHtml(nav, file, title))}${h1[0]}\n${region("meta", `<p class="page-meta">${minutes} min read</p>`)}`.replace(/\n$/, ""))
  }
  // Footer before the end of the content, outline after the end of main
  const end = /\n*<\/div>\s*<\/main>/.exec(page)
  if (end) {
    page = page.slice(0, end.index) + "\n\n" + region("footer", footerHtml(nav, file, title)).replace(/\n$/, "") + page.slice(end.index).replace(/^\n*/, "\n")
  }
  const outline = outlineHtml(headingsOf(page.slice(page.indexOf("<main"), page.lastIndexOf("</main>"))))
  page = page.replace(/<\/main>\n?/, () => `</main>\n${outline ? region("outline", outline) : ""}`)
  return crlf ? page.replace(/\n/g, "\r\n") : page
}

function main() {
  const check = process.argv.includes("--check")
  const nav = readNav()
  const files = pageFiles()
  const listed = new Set(nav.sections.flatMap((s) => s.pages.map((p) => p.file)))
  const problems = []
  for (const file of listed) if (!files.includes(file) && !readableFile(file)) problems.push(`nav.json lists ${file}, which does not exist`)
  const stale = []
  for (const file of files) {
    const path = join(docs, file)
    const html = readFileSync(path, "utf8")
    const next = generatePage(html, nav, file)
    if (next === null) {
      problems.push(`${file} needs <aside class="sidebar"> and <main>`)
    } else if (next !== html) {
      stale.push(file)
      if (!check) writeFileSync(path, next)
    }
  }
  if (problems.length === 0) {
    const path = join(docs, "llms.txt")
    const old = readableFile("llms.txt") ? readFileSync(path, "utf8") : ""
    const next = llmsText(nav, (file) => readFileSync(join(docs, file), "utf8"))
    if (old.replace(/\r\n/g, "\n") !== next) {
      stale.push("llms.txt")
      if (!check) writeFileSync(path, next)
    }
  }
  for (const p of problems) console.error(p)
  if (check && stale.length > 0) {
    console.error(`These pages are out of date: ${stale.join(", ")}\nRun: node docs/tools/build-docs.mjs`)
  }
  if (problems.length > 0 || (check && stale.length > 0)) process.exit(1)
  console.log(check ? "Generated parts are up to date" : `Generated parts written (${stale.length} of ${files.length + 1} files changed)`)
}

function readableFile(file) {
  try {
    readFileSync(join(docs, file))
    return true
  } catch {
    return false
  }
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) main()
