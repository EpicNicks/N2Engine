#!/usr/bin/env node
// Generates the parts of every docs page that come from one source instead of being copied by hand (issue #524).
//
//   node docs/tools/build-docs.mjs          rewrites the sidebar of every docs/*.html from docs/nav.json
//   node docs/tools/build-docs.mjs --check  exits 1 when a page's sidebar is not what nav.json makes (and says which)
//
// docs/nav.json is the table of contents: sections, each with pages (file and title). Add a page there and run this; no page
// is edited by hand to add a link. The page the sidebar is in gets aria-current="page" on its own entry. Only the text from
// `<aside class="sidebar">` to `</aside>` is replaced, in every page and in _template.html; each file keeps its own line endings.
// Plain Node 16 or later, no npm packages. Run build-search-index.mjs after it when a page's text changed.
import { readFileSync, writeFileSync, readdirSync } from "node:fs"
import { dirname, join } from "node:path"
import { fileURLToPath } from "node:url"

const docs = join(dirname(fileURLToPath(import.meta.url)), "..")
const escapeHtml = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")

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
  const lines = ['<aside class="sidebar">', '<a class="brand" href="index.html">N2Engine</a>', '<p class="brand-sub">Behaviour reference</p>', '<nav aria-label="Documentation">']
  for (const section of nav.sections) {
    lines.push("<div>", `<h2>${escapeHtml(section.title)}</h2>`, "<ul>")
    for (const page of section.pages) {
      const here = page.file === current ? ' aria-current="page"' : ""
      lines.push(`<li><a href="${page.file}"${here}>${escapeHtml(page.title)}</a></li>`)
    }
    lines.push("</ul>", "</div>")
  }
  lines.push("</nav>", "</aside>")
  return lines.join("\n")
}

const Block = /<aside class="sidebar">[\s\S]*?<\/aside>/

/** What `html` becomes with its sidebar replaced; null when it has none */
export function withSidebar(html, nav, file) {
  if (!Block.test(html)) return null
  const eol = html.includes("\r\n") ? "\r\n" : "\n"
  const sidebar = sidebarFor(nav, file).replace(/\n/g, eol)
  return html.replace(Block, () => sidebar)
}

function main() {
  const check = process.argv.includes("--check")
  const nav = readNav()
  const files = readdirSync(docs).filter((f) => f.endsWith(".html"))
  const listed = new Set(nav.sections.flatMap((s) => s.pages.map((p) => p.file)))
  const problems = []
  for (const file of listed) if (!files.includes(file)) problems.push(`nav.json lists ${file}, which does not exist`)
  const stale = []
  for (const file of files) {
    const path = join(docs, file)
    const html = readFileSync(path, "utf8")
    const next = withSidebar(html, nav, file)
    if (next === null) {
      problems.push(`${file} has no <aside class="sidebar">`)
    } else if (next !== html) {
      stale.push(file)
      if (!check) writeFileSync(path, next)
    }
  }
  for (const p of problems) console.error(p)
  if (check && stale.length > 0) {
    console.error(`The sidebar is out of date in: ${stale.join(", ")}\nRun: node docs/tools/build-docs.mjs`)
  }
  if (problems.length > 0 || (check && stale.length > 0)) process.exit(1)
  console.log(check ? "Sidebars are up to date" : `Sidebars written (${stale.length} of ${files.length} pages changed)`)
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) main()
