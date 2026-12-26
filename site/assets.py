import html
from typing import Dict, List, Tuple


SITE_CSS = """
:root {
  --bg: #f6f7f5;
  --surface: #ffffff;
  --surface-tint: #edf1ef;
  --ink: #14191c;
  --ink-muted: #49565e;
  --border: #d5dcdf;
  --border-strong: #b6c2c7;
  --accent: #0f5c63;
  --accent-hover: #0a4348;
  --accent-tint: #e6f2f2;
  --accent-border: #b3d4d7;
  --code-bg: #f1f4f2;
  --tok-kw: #0f5c63;
  --tok-ty: #1f4769;
  --tok-str: #7d4310;
  --tok-num: #5b3a70;
  --status-ok-bg: #e9f5ef;
  --status-ok-fg: #0d5438;
  --status-warn-bg: #fdf4e3;
  --status-warn-fg: #7a4904;
  --status-gap-bg: #fcecee;
  --status-gap-fg: #871d2a;
  --font-sans: "IBM Plex Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif;
  --font-mono: "IBM Plex Mono", ui-monospace, SFMono-Regular, Menlo, monospace;
  --text-h2: 1.5rem;
  --text-body: 1rem;
  --text-sm: 0.875rem;
  --measure: 66ch;
  --page-max: 1180px;
}

*, *::before, *::after {
  box-sizing: border-box;
}

html {
  scroll-behavior: smooth;
  scroll-padding-top: 4.5rem;
  background: var(--bg);
  color: var(--ink);
}

body {
  margin: 0;
  font-family: var(--font-sans);
  font-size: var(--text-body);
  line-height: 1.65;
  color: var(--ink);
  background: var(--bg);
  font-variant-numeric: tabular-nums;
  -webkit-font-smoothing: antialiased;
  text-rendering: optimizeLegibility;
  overflow-x: hidden;
}

figure {
  margin: 0;
}

a {
  color: var(--accent);
  text-decoration: underline;
  text-decoration-color: var(--accent-border);
  text-underline-offset: 0.18em;
  text-decoration-thickness: 1px;
  transition: color 160ms cubic-bezier(0.22, 1, 0.36, 1),
    text-decoration-color 160ms cubic-bezier(0.22, 1, 0.36, 1);
}

a:hover {
  color: var(--accent-hover);
  text-decoration-color: var(--accent-hover);
}

code {
  font-family: var(--font-mono);
  font-size: 0.875em;
  background: var(--surface-tint);
  color: var(--ink);
  padding: 0.1em 0.36em;
  border-radius: 4px;
  overflow-wrap: anywhere;
}

pre {
  margin: 1.25rem 0;
  padding: 1.1rem 1.25rem;
  background: var(--code-bg);
  border: 1px solid var(--border);
  border-radius: 6px;
  overflow-x: auto;
  -webkit-overflow-scrolling: touch;
  line-height: 1.55;
}

pre code {
  background: transparent;
  padding: 0;
  border-radius: 0;
  font-size: var(--text-sm);
  overflow-wrap: normal;
  white-space: pre;
}

.tok-kw {
  color: var(--tok-kw);
  font-weight: 600;
}

.tok-ty {
  color: var(--tok-ty);
  font-weight: 500;
}

.tok-str {
  color: var(--tok-str);
}

.tok-num {
  color: var(--tok-num);
}

.tok-cmt {
  color: var(--ink-muted);
  font-style: italic;
}

.topbar {
  position: sticky;
  top: 0;
  z-index: 30;
  background: rgba(246, 247, 245, 0.94);
  backdrop-filter: blur(8px);
  border-bottom: 1px solid var(--border);
}

.topbar-inner {
  max-width: var(--page-max);
  margin: 0 auto;
  padding: 0.85rem 1.5rem;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1.25rem;
}

.brand {
  font-size: 1.125rem;
  font-weight: 700;
  letter-spacing: -0.025em;
  color: var(--ink);
  text-decoration: none;
  white-space: nowrap;
}

.brand:hover {
  color: var(--accent);
}

.top-right {
  display: flex;
  align-items: center;
  gap: 1.25rem;
  min-width: 0;
}

.nav-links {
  display: flex;
  align-items: center;
  gap: 1.15rem;
  overflow-x: auto;
  scrollbar-width: none;
}

.nav-links::-webkit-scrollbar {
  display: none;
}

.nav-links a {
  font-size: var(--text-sm);
  font-weight: 500;
  color: var(--ink-muted);
  text-decoration: none;
  white-space: nowrap;
  padding: 0.15rem 0;
  border-bottom: 1px solid transparent;
  transition: color 160ms cubic-bezier(0.22, 1, 0.36, 1),
    border-color 160ms cubic-bezier(0.22, 1, 0.36, 1);
}

.nav-links a:hover,
.nav-links a[aria-current="page"] {
  color: var(--ink);
  border-bottom-color: var(--accent);
}

.search-btn {
  appearance: none;
  font-family: var(--font-sans);
  font-size: var(--text-sm);
  font-weight: 500;
  color: var(--ink-muted);
  background: var(--surface);
  border: 1px solid var(--border-strong);
  border-radius: 5px;
  padding: 0.3rem 0.65rem;
  cursor: pointer;
  white-space: nowrap;
  transition: border-color 160ms cubic-bezier(0.22, 1, 0.36, 1),
    color 160ms cubic-bezier(0.22, 1, 0.36, 1);
}

.search-btn:hover {
  color: var(--ink);
  border-color: var(--accent);
}

.page {
  max-width: var(--page-max);
  margin: 0 auto;
  padding: 3rem 1.5rem 5rem;
}

.home-opening {
  padding: 0.5rem 0 2.75rem;
  border-bottom: 1px solid var(--border-strong);
}

h1 {
  margin: 0 0 1rem;
  font-size: clamp(2.15rem, 4.5vw, 3.35rem);
  line-height: 1.07;
  font-weight: 700;
  letter-spacing: -0.032em;
  color: var(--ink);
  max-width: 26ch;
}

.deck {
  margin: 0 0 1.6rem;
  font-size: var(--text-body);
  color: var(--ink-muted);
  max-width: 60ch;
}

.primary-cta {
  display: inline-block;
  font-size: var(--text-body);
  font-weight: 600;
  color: #ffffff;
  background: var(--accent);
  border: 1px solid var(--accent);
  border-radius: 5px;
  padding: 0.65rem 1.25rem;
  text-decoration: none;
  transition: background-color 160ms cubic-bezier(0.22, 1, 0.36, 1),
    border-color 160ms cubic-bezier(0.22, 1, 0.36, 1);
}

.primary-cta:hover {
  color: #ffffff;
  background: var(--accent-hover);
  border-color: var(--accent-hover);
}

section {
  padding: 2.75rem 0;
  border-bottom: 1px solid var(--border);
}

section:last-of-type {
  border-bottom: 0;
  padding-bottom: 1rem;
}

h2 {
  margin: 0 0 1.15rem;
  font-size: var(--text-h2);
  line-height: 1.24;
  font-weight: 700;
  letter-spacing: -0.02em;
  color: var(--ink);
}

h3 {
  margin: 1.5rem 0 0.5rem;
  font-size: var(--text-body);
  line-height: 1.4;
  font-weight: 600;
  letter-spacing: -0.01em;
  color: var(--ink);
}

h4 {
  margin: 1.25rem 0 0.4rem;
  font-size: var(--text-sm);
  line-height: 1.4;
  font-weight: 600;
  color: var(--ink);
}

p {
  margin: 0 0 1rem;
  max-width: var(--measure);
}

p:last-child {
  margin-bottom: 0;
}

ul, ol {
  margin: 0 0 1.15rem;
  padding-left: 1.35rem;
  max-width: var(--measure);
}

li {
  margin-bottom: 0.55rem;
}

li:last-child {
  margin-bottom: 0;
}

hr {
  border: 0;
  border-top: 1px solid var(--border);
  margin: 2rem 0;
}

blockquote {
  margin: 1.25rem 0;
  padding: 0.9rem 1.2rem;
  border-left: 3px solid var(--accent);
  background: var(--surface);
  color: var(--ink);
}

blockquote p {
  max-width: none;
}

.code-stage {
  margin-top: 2.25rem;
  background: var(--surface);
  border: 1px solid var(--border);
}

.stage-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 0.75rem 1.25rem;
  padding: 0.8rem 1.15rem;
  border-bottom: 1px solid var(--border);
  background: var(--surface-tint);
}

.tablist {
  display: inline-flex;
  border: 1px solid var(--border-strong);
  border-radius: 5px;
  overflow: hidden;
  background: var(--surface);
}

.tab-btn {
  appearance: none;
  font-family: var(--font-sans);
  font-size: var(--text-sm);
  font-weight: 500;
  color: var(--ink-muted);
  background: transparent;
  border: 0;
  border-right: 1px solid var(--border);
  padding: 0.4rem 0.85rem;
  cursor: pointer;
  transition: background-color 150ms cubic-bezier(0.22, 1, 0.36, 1),
    color 150ms cubic-bezier(0.22, 1, 0.36, 1);
}

.tab-btn:last-child {
  border-right: 0;
}

.tab-btn[aria-selected="true"] {
  background: var(--accent);
  color: #ffffff;
}

.stage-file {
  font-size: var(--text-sm);
  color: var(--ink-muted);
}

.stage-panel {
  display: none;
  padding: 1.15rem 1.25rem 1.25rem;
}

.stage-panel.active {
  display: block;
}

.stage-panel pre {
  margin: 0.75rem 0 0;
}

.stage-note {
  font-size: var(--text-sm);
  color: var(--ink-muted);
  max-width: 70ch;
}

.pillars-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 2rem 3rem;
  margin-top: 1.5rem;
}

.pillar {
  border-top: 2px solid var(--border-strong);
  padding-top: 1.05rem;
}

.pillar h3 {
  margin-top: 0;
}

.pillar p {
  color: var(--ink-muted);
  max-width: none;
}

.pillar-metric {
  margin-top: 0.65rem;
  font-size: var(--text-sm);
  font-weight: 600;
  color: var(--ink);
}

.dir-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 1.75rem 2.5rem;
  margin-top: 1.5rem;
}

.dir-col {
  border-top: 1px solid var(--border-strong);
  padding-top: 1rem;
}

.dir-col h3 {
  margin-top: 0;
}

.dir-list {
  list-style: none;
  padding: 0;
  margin: 0.65rem 0 0;
  max-width: none;
}

.dir-list li {
  padding: 0.5rem 0;
  border-bottom: 1px solid var(--border);
  margin-bottom: 0;
}

.dir-list li:last-child {
  border-bottom: 0;
}

.dir-desc {
  display: block;
  font-size: var(--text-sm);
  color: var(--ink-muted);
  margin-top: 0.15rem;
}

.docs-shell {
  max-width: var(--page-max);
  margin: 0 auto;
  padding: 2rem 1.5rem 5rem;
  display: grid;
  grid-template-columns: 232px minmax(0, 1fr) 204px;
  gap: 2.5rem;
  align-items: start;
}

.docs-shell-wide {
  grid-template-columns: 232px minmax(0, 1fr);
}

.docs-shell-wide table th,
.docs-shell-wide table td {
  padding: 0.7rem 0.75rem;
}

.sidebar {
  position: sticky;
  top: 4.5rem;
  max-height: 44rem;
  overflow-y: auto;
  padding-right: 0.75rem;
  border-right: 1px solid var(--border);
}

.side-group {
  margin-bottom: 1.35rem;
}

.side-title {
  font-size: var(--text-sm);
  font-weight: 600;
  color: var(--ink);
  margin: 0 0 0.45rem;
}

.side-list {
  list-style: none;
  padding: 0;
  margin: 0;
  max-width: none;
}

.side-list li {
  margin-bottom: 0.2rem;
}

.side-list a {
  display: block;
  font-size: var(--text-sm);
  color: var(--ink-muted);
  text-decoration: none;
  padding: 0.22rem 0.45rem;
  border-left: 2px solid transparent;
  transition: color 150ms cubic-bezier(0.22, 1, 0.36, 1),
    border-color 150ms cubic-bezier(0.22, 1, 0.36, 1),
    background-color 150ms cubic-bezier(0.22, 1, 0.36, 1);
}

.side-list a:hover {
  color: var(--ink);
  background: var(--surface-tint);
}

.side-list a[aria-current="page"] {
  color: var(--accent);
  font-weight: 600;
  border-left-color: var(--accent);
  background: var(--accent-tint);
}

.doc-article {
  min-width: 0;
}

.doc-article h1 {
  font-size: clamp(1.9rem, 3.6vw, 2.55rem);
  max-width: 28ch;
  margin-bottom: 0.75rem;
}

.doc-meta-line {
  font-size: var(--text-sm);
  color: var(--ink-muted);
  padding-bottom: 1.25rem;
  margin-bottom: 1.75rem;
  border-bottom: 1px solid var(--border-strong);
}

.archive-note {
  padding: 0.9rem 1.1rem;
  margin: 0 0 1.75rem;
  background: var(--status-warn-bg);
  border-left: 3px solid var(--status-warn-fg);
  font-size: var(--text-sm);
  color: var(--ink);
}

.toc-rail {
  position: sticky;
  top: 4.5rem;
  max-height: 44rem;
  overflow-y: auto;
  padding-left: 0.85rem;
  border-left: 1px solid var(--border);
}

.toc-rail ul {
  list-style: none;
  padding: 0;
  margin: 0.5rem 0 0;
  max-width: none;
}

.toc-rail li {
  margin-bottom: 0.3rem;
}

.toc-rail li.toc-h3 {
  padding-left: 0.75rem;
}

.toc-rail a {
  font-size: var(--text-sm);
  color: var(--ink-muted);
  text-decoration: none;
}

.toc-rail a:hover {
  color: var(--accent);
}

.mobile-drawer-bar {
  display: none;
  margin-bottom: 1.25rem;
}

.drawer-toggle {
  appearance: none;
  font-family: var(--font-sans);
  font-size: var(--text-sm);
  font-weight: 600;
  color: var(--ink);
  background: var(--surface);
  border: 1px solid var(--border-strong);
  border-radius: 5px;
  padding: 0.45rem 0.85rem;
  cursor: pointer;
}

.pager {
  margin-top: 3rem;
  padding-top: 1.25rem;
  border-top: 1px solid var(--border-strong);
  display: flex;
  justify-content: space-between;
  gap: 1rem;
  flex-wrap: wrap;
  font-size: var(--text-sm);
}

.chk {
  display: inline-block;
  font-size: var(--text-sm);
  font-weight: 600;
  padding: 0.05rem 0.42rem;
  border-radius: 4px;
  margin-right: 0.25rem;
}

.chk-done {
  background: var(--status-ok-bg);
  color: var(--status-ok-fg);
}

.chk-open {
  background: var(--surface-tint);
  color: var(--ink-muted);
}

.table-wrap {
  margin: 1.35rem 0;
  background: var(--surface);
  border: 1px solid var(--border);
  overflow-x: auto;
  -webkit-overflow-scrolling: touch;
}

table {
  width: 100%;
  border-collapse: collapse;
  font-size: var(--text-sm);
  line-height: 1.55;
}

thead th {
  text-align: left;
  font-weight: 600;
  color: var(--ink);
  background: var(--surface-tint);
  padding: 0.8rem 0.95rem;
  border-bottom: 1px solid var(--border-strong);
  vertical-align: bottom;
}

tbody td {
  padding: 0.85rem 0.95rem;
  border-bottom: 1px solid var(--border);
  vertical-align: top;
}

tbody tr:last-child td {
  border-bottom: 0;
}

.doc-header {
  padding-bottom: 2rem;
  border-bottom: 1px solid var(--border-strong);
}

.meta-band {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 1rem 1.5rem;
  padding-top: 1.25rem;
  border-top: 1px solid var(--border);
}

.meta-item {
  display: flex;
  flex-direction: column;
  gap: 0.25rem;
  min-width: 0;
}

.meta-label {
  font-size: var(--text-sm);
  font-weight: 600;
  color: var(--ink);
}

.meta-value {
  font-size: var(--text-sm);
  color: var(--ink-muted);
  overflow-wrap: anywhere;
}

.summary-split {
  display: grid;
  grid-template-columns: minmax(0, 1.35fr) minmax(0, 1fr);
  gap: 2rem 3rem;
  align-items: start;
}

.verdict-note {
  background: var(--surface);
  border-top: 2px solid var(--accent);
  border-right: 1px solid var(--border);
  border-bottom: 1px solid var(--border);
  border-left: 1px solid var(--border);
  padding: 1.35rem 1.5rem;
}

.verdict-note h3,
.verdict-note p {
  margin-top: 0;
  max-width: none;
}

.charts-grid {
  margin-top: 2rem;
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 1.5rem;
}

.chart-frame {
  background: var(--surface);
  border: 1px solid var(--border);
  padding: 1.3rem 1.35rem;
  display: flex;
  flex-direction: column;
  gap: 0.75rem;
}

.chart-frame h3 {
  margin: 0;
}

.chart-caption {
  font-size: var(--text-sm);
  color: var(--ink-muted);
  max-width: none;
}

.chart-svg {
  width: 100%;
  height: auto;
  display: block;
}

.two-col {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 2rem 3rem;
  margin-top: 1.5rem;
}

.editorial-block {
  border-top: 1px solid var(--border-strong);
  padding-top: 1.15rem;
}

.editorial-block h3 {
  margin-top: 0;
}

.editorial-block p,
.editorial-block ul {
  max-width: none;
}

.col-topic {
  width: 19%;
  font-weight: 600;
}

.col-claim {
  width: 24%;
  color: var(--ink-muted);
}

.col-status {
  width: 13%;
  white-space: nowrap;
}

.col-truth {
  width: 44%;
}

.status-cell {
  display: inline-block;
  padding: 0.18rem 0.55rem;
  border-radius: 4px;
  font-size: var(--text-sm);
  font-weight: 600;
}

.status-ok {
  background: var(--status-ok-bg);
  color: var(--status-ok-fg);
}

.status-warn {
  background: var(--status-warn-bg);
  color: var(--status-warn-fg);
}

.status-gap {
  background: var(--status-gap-bg);
  color: var(--status-gap-fg);
}

.takeaways-grid,
.sources-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 1.75rem 2.25rem;
  margin-top: 1.5rem;
}

.takeaway {
  border-top: 2px solid var(--border-strong);
  padding-top: 1rem;
}

.takeaway h3,
.source-col h3 {
  margin-top: 0;
}

.takeaway p {
  color: var(--ink-muted);
  max-width: none;
}

.source-col {
  border-top: 1px solid var(--border);
  padding-top: 0.95rem;
}

.source-col ul {
  list-style: none;
  padding: 0;
  margin: 0.5rem 0 0;
  max-width: none;
  font-size: var(--text-sm);
}

.mod-block {
  padding: 1.5rem 0;
  border-top: 1px solid var(--border);
}

.mod-head {
  display: flex;
  justify-content: space-between;
  align-items: baseline;
  flex-wrap: wrap;
  gap: 0.5rem 1rem;
  margin-bottom: 0.65rem;
}

.mod-head h3 {
  margin: 0;
}

.mod-meta {
  font-size: var(--text-sm);
  color: var(--ink-muted);
}

.sig-list {
  list-style: none;
  padding: 0;
  margin: 0.6rem 0 0;
  max-width: none;
}

.sig-list li {
  margin-bottom: 0.35rem;
  font-size: var(--text-sm);
}

.search-backdrop {
  position: fixed;
  inset: 0;
  z-index: 60;
  background: rgba(20, 25, 28, 0.45);
  display: none;
  align-items: flex-start;
  justify-content: center;
  padding: 4.5rem 1rem 2rem;
}

.search-backdrop.open {
  display: flex;
}

.search-dialog {
  width: 100%;
  max-width: 620px;
  background: var(--surface);
  border: 1px solid var(--border-strong);
  border-radius: 8px;
  overflow: hidden;
}

.search-top {
  display: flex;
  align-items: center;
  border-bottom: 1px solid var(--border);
  padding: 0.65rem 0.9rem;
  gap: 0.75rem;
}

.search-input {
  flex: 1;
  border: 0;
  outline: 0;
  font-family: var(--font-sans);
  font-size: var(--text-body);
  color: var(--ink);
  background: transparent;
}

.search-results {
  max-height: 28rem;
  overflow-y: auto;
  list-style: none;
  padding: 0;
  margin: 0;
  max-width: none;
}

.search-results li {
  margin: 0;
  border-bottom: 1px solid var(--border);
}

.search-results li:last-child {
  border-bottom: 0;
}

.search-results a {
  display: block;
  padding: 0.7rem 0.95rem;
  text-decoration: none;
  color: var(--ink);
}

.search-results a:hover {
  background: var(--surface-tint);
}

.search-sub {
  display: block;
  font-size: var(--text-sm);
  color: var(--ink-muted);
}

footer {
  max-width: var(--page-max);
  margin: 0 auto;
  padding: 1.5rem 1.5rem 3.5rem;
  border-top: 1px solid var(--border-strong);
  font-size: var(--text-sm);
  color: var(--ink-muted);
  display: flex;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 0.75rem 1.5rem;
}

@media (max-width: 1180px) {
  .docs-shell {
    grid-template-columns: 224px minmax(0, 1fr);
  }

  .toc-rail {
    display: none;
  }
}

@media (max-width: 960px) {
  .meta-band {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }

  .summary-split,
  .charts-grid,
  .two-col,
  .pillars-grid,
  .dir-grid,
  .takeaways-grid,
  .sources-grid {
    grid-template-columns: minmax(0, 1fr);
  }

  .docs-shell {
    grid-template-columns: minmax(0, 1fr);
    gap: 1.25rem;
  }

  .mobile-drawer-bar {
    display: block;
  }

  .sidebar {
    position: static;
    max-height: none;
    border-right: 0;
    border-bottom: 1px solid var(--border);
    padding: 0 0 1rem;
    display: none;
  }

  .sidebar.open {
    display: block;
  }
}

@media (max-width: 640px) {
  .topbar-inner {
    padding: 0.75rem 1rem;
    gap: 0.75rem;
  }

  .top-right {
    gap: 0.75rem;
  }

  .nav-links {
    gap: 0.7rem;
  }

  .page,
  .docs-shell {
    padding: 1.75rem 1rem 3.25rem;
  }

  section {
    padding: 2.15rem 0;
  }

  .meta-band {
    grid-template-columns: minmax(0, 1fr);
  }

  .table-wrap {
    overflow-x: visible;
    background: transparent;
    border: 0;
  }

  table,
  table thead,
  table tbody,
  table th,
  table td,
  table tr {
    display: block;
    width: 100%;
  }

  table thead {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
  }

  table tbody tr {
    background: var(--surface);
    border: 1px solid var(--border);
    padding: 0.9rem 1rem;
    margin-bottom: 0.9rem;
  }

  table tbody tr:last-child {
    margin-bottom: 0;
  }

  table tbody td {
    padding: 0.35rem 0;
    border-bottom: 0;
    width: 100%;
  }

  table tbody td::before {
    content: attr(data-label);
    display: block;
    font-weight: 600;
    color: var(--ink);
    margin-bottom: 0.15rem;
  }

  table tbody td:first-child::before {
    display: none;
  }

  table tbody td:first-child {
    font-size: var(--text-body);
    font-weight: 600;
    padding-top: 0;
    padding-bottom: 0.5rem;
    border-bottom: 1px solid var(--border);
    margin-bottom: 0.45rem;
  }

  footer {
    padding: 1.25rem 1rem 2.5rem;
  }
}

@media (prefers-reduced-motion: reduce) {
  html {
    scroll-behavior: auto;
  }

  a,
  .nav-links a,
  .search-btn,
  .primary-cta,
  .tab-btn,
  .side-list a {
    transition: none;
  }
}
""".strip()


SITE_JS = """
(function () {
  var root = document.documentElement.getAttribute("data-root") || "./";
  var drawerBtn = document.getElementById("drawer-toggle");
  var sidebar = document.getElementById("docs-sidebar");
  if (drawerBtn && sidebar) {
    drawerBtn.addEventListener("click", function () {
      var open = sidebar.classList.toggle("open");
      drawerBtn.setAttribute("aria-expanded", open ? "true" : "false");
    });
  }
  var tabs = document.querySelectorAll("[data-tab-target]");
  for (var i = 0; i < tabs.length; i++) {
    tabs[i].addEventListener("click", function () {
      var id = this.getAttribute("data-tab-target");
      for (var j = 0; j < tabs.length; j++) {
        tabs[j].setAttribute("aria-selected", tabs[j] === this ? "true" : "false");
      }
      var panels = document.querySelectorAll(".stage-panel");
      for (var k = 0; k < panels.length; k++) {
        panels[k].classList.toggle("active", panels[k].id === id);
      }
    });
  }
  var backdrop = document.getElementById("search-backdrop");
  var openBtn = document.getElementById("search-open");
  var closeBtn = document.getElementById("search-close");
  var input = document.getElementById("search-input");
  var list = document.getElementById("search-results");
  var indexData = null;

  function renderHits(q) {
    if (!list || !indexData) {
      return;
    }
    var term = q.trim().toLowerCase();
    var hits = [];
    for (var idx = 0; idx < indexData.length; idx++) {
      var item = indexData[idx];
      var hay = (item.title + " " + item.section + " " + item.summary).toLowerCase();
      if (!term || hay.indexOf(term) !== -1) {
        hits.push(item);
      }
      if (hits.length >= 24) {
        break;
      }
    }
    list.innerHTML = "";
    if (!hits.length) {
      var empty = document.createElement("li");
      empty.innerHTML = '<a href="#">No matching pages or symbols</a>';
      list.appendChild(empty);
      return;
    }
    for (var h = 0; h < hits.length; h++) {
      var li = document.createElement("li");
      var a = document.createElement("a");
      a.href = root + hits[h].url;
      a.textContent = hits[h].title;
      var sub = document.createElement("span");
      sub.className = "search-sub";
      sub.textContent = hits[h].section + " · " + hits[h].summary;
      a.appendChild(sub);
      li.appendChild(a);
      list.appendChild(li);
    }
  }

  function openSearch() {
    if (!backdrop) {
      return;
    }
    backdrop.classList.add("open");
    if (input) {
      input.focus();
      input.select();
    }
    if (!indexData) {
      fetch(root + "search-index.json")
        .then(function (r) { return r.json(); })
        .then(function (data) {
          indexData = data;
          renderHits(input ? input.value : "");
        })
        .catch(function () {
          indexData = [];
        });
    } else {
      renderHits(input ? input.value : "");
    }
  }

  function closeSearch() {
    if (backdrop) {
      backdrop.classList.remove("open");
    }
  }

  if (openBtn) {
    openBtn.addEventListener("click", openSearch);
  }
  if (closeBtn) {
    closeBtn.addEventListener("click", closeSearch);
  }
  if (backdrop) {
    backdrop.addEventListener("click", function (ev) {
      if (ev.target === backdrop) {
        closeSearch();
      }
    });
  }
  if (input) {
    input.addEventListener("input", function () {
      renderHits(input.value);
    });
  }
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") {
      closeSearch();
    } else if (
      (ev.key === "/" || ((ev.metaKey || ev.ctrlKey) && ev.key.toLowerCase() === "k")) &&
      document.activeElement !== input
    ) {
      ev.preventDefault();
      openSearch();
    }
  });
})();
""".strip()


def render_shell(
    title: str,
    description: str,
    rel_root: str,
    active_nav: str,
    body_html: str,
    footer_note: str,
) -> str:
    nav_items = [
        ("reference", "Docs", f"{rel_root}docs/reference.html"),
        ("agent_spec", "Agent Spec", f"{rel_root}docs/agent_spec.html"),
        ("stdlib", "Stdlib", f"{rel_root}stdlib.html"),
        ("benchmarks", "Benchmarks", f"{rel_root}docs/benchmarks.html"),
        ("roadmap", "Roadmap", f"{rel_root}docs/strategic_roadmap.html"),
    ]
    nav_html = []
    for key, label, href in nav_items:
        cur = ' aria-current="page"' if key == active_nav else ""
        nav_html.append(f'<a href="{href}"{cur}>{label}</a>')
    return (
        f'<!DOCTYPE html><html lang="en" data-root="{rel_root}"><head>'
        '<meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width, initial-scale=1">'
        f"<title>{html.escape(title)}</title>"
        f'<meta name="description" content="{html.escape(description, quote=True)}">'
        '<link rel="preconnect" href="https://fonts.googleapis.com">'
        '<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>'
        '<link href="https://fonts.googleapis.com/css2?family=IBM+Plex+Mono:wght@400;500'
        '&family=IBM+Plex+Sans:wght@400;500;600;700&display=swap" rel="stylesheet">'
        f'<link rel="stylesheet" href="{rel_root}assets/site.css">'
        "</head><body>"
        '<header class="topbar"><div class="topbar-inner">'
        f'<a class="brand" href="{rel_root}index.html">Rain</a>'
        '<div class="top-right">'
        '<nav class="nav-links" aria-label="Primary">'
        + "".join(nav_html)
        + "</nav>"
        '<button type="button" id="search-open" class="search-btn" '
        'aria-label="Search documentation">Search</button>'
        "</div></div></header>"
        + body_html
        + "<footer>"
        f"<span>{footer_note}</span>"
        '<span><a href="https://github.com/robertguss/rain">github.com/robertguss/rain</a></span>'
        "</footer>"
        '<div id="search-backdrop" class="search-backdrop" role="dialog" '
        'aria-modal="true" aria-label="Search Rain documentation">'
        '<div class="search-dialog"><div class="search-top">'
        '<input id="search-input" class="search-input" type="search" '
        'placeholder="Search docs, modules, or symbols..." autocomplete="off">'
        '<button type="button" id="search-close" class="search-btn">Esc</button>'
        '</div><ul id="search-results" class="search-results"></ul></div></div>'
        f'<script src="{rel_root}assets/site.js" defer></script>'
        "</body></html>"
    )


def render_home_body(
    metrics: Dict[str, str],
    samples: List[Tuple[str, str, str, str, str]],
) -> str:
    tab_btns: List[str] = []
    tab_panels: List[str] = []
    for idx, (tid, label, rel_path, summary, highlighted) in enumerate(samples):
        sel = "true" if idx == 0 else "false"
        act = " active" if idx == 0 else ""
        tab_btns.append(
            f'<button type="button" class="tab-btn" role="tab" '
            f'aria-selected="{sel}" data-tab-target="{tid}">{html.escape(label)}</button>'
        )
        gh = f"https://github.com/robertguss/rain/blob/main/{rel_path}"
        tab_panels.append(
            f'<div id="{tid}" class="stage-panel{act}" role="tabpanel">'
            f'<p class="stage-note">{html.escape(summary)} '
            f'(<a href="{gh}">{html.escape(rel_path)}</a>)</p>'
            f'<pre><code class="lang-rain">{highlighted}</code></pre></div>'
        )
    return (
        '<main class="page">'
        '<section class="home-opening">'
        "<h1>Native systems code with explicit safety boundaries.</h1>"
        "<p class=\"deck\">Rain is an experimental pre-1.0 native systems language with a "
        "zero-dependency C17 compiler and runtime, region memory safety, scoped concurrency, "
        "deterministic simulation, and mechanized Lean 4 models.</p>"
        '<a class="primary-cta" href="docs/quickstart.html">Read 15-Minute Quickstart</a>'
        '<div class="code-stage">'
        '<div class="stage-head">'
        '<div class="tablist" role="tablist" aria-label="Rain code examples">'
        + "".join(tab_btns)
        + '</div><span class="stage-file">Excerpts from examples/</span></div>'
        + "".join(tab_panels)
        + "</div></section>"
        "<section>"
        "<h2>Engineered for real systems code and honest trust boundaries</h2>"
        "<p>See <code>docs/STRATEGIC_ROADMAP.md</code> for the active pre-1.0 roadmap "
        "and <code>docs/AGENT_SPEC.md</code> for the low-token AI agent contract.</p>"
        '<div class="pillars-grid">'
        '<article class="pillar"><h3>Zero-dependency C17 compiler and runtime</h3>'
        "<p>Upfront bounded arena compilation via native Rain CLI + Clang into one global "
        "content-addressed LRU cache, leaving zero bytes of per-repository build bloat.</p>"
        f'<p class="pillar-metric">{metrics["src_loc"]} LOC across {metrics["src_files"]} '
        "C17 compiler files · 0 Bison conflicts</p></article>"
        '<article class="pillar"><h3>Mechanized Lean 4 and dual TLA+ models</h3>'
        "<p>Constructive Lean 4 abstract models locked by SHA-256 definition hashes and "
        "tamper self-tests, paired with TLC models of Cown locks and M:N fibers.</p>"
        f'<p class="pillar-metric">{metrics["theorems"]} locked Lean theorems · '
        f'{metrics["definitions"]} locked defs · '
        f'{metrics["tamper_checks"]} tamper checks</p></article>'
        '<article class="pillar"><h3>Built-in deterministic simulation</h3>'
        "<p>Compile modules into a single-token cooperative scheduler with fault-injected "
        "TCP/UDP partitions, WAL crashes, OOM, and 1-minimal trace shrinking.</p>"
        f'<p class="pillar-metric">{metrics["workload_count"]} systems workloads under '
        "rain sim and sanitizers</p></article>"
        '<article class="pillar"><h3>Uncolored M:N fibers and zero-copy wire I/O</h3>'
        "<p>Structured fork-join scopes run on 256 KiB guard-paged epoll/kqueue fibers "
        "alongside Wuffs/LUF bounds-checked slices, compact wire structs, and audited FFI.</p>"
        f'<p class="pillar-metric">v{html.escape(metrics["version"])} pre-1.0 release</p>'
        "</article></div></section>"
        "<section>"
        "<h2>Documentation directory</h2>"
        "<p>All living guides are generated directly from the Markdown files and Rain sources "
        "on <code>main</code> so the site stays synchronized with the codebase.</p>"
        '<div class="dir-grid">'
        '<div class="dir-col"><h3>Core living docs</h3><ul class="dir-list">'
        '<li><a href="docs/agent_spec.html">Agent Spec (&lt;4k tokens)</a>'
        '<span class="dir-desc">CI-compiled low-token authoring contract for AI agents</span>'
        "</li>"
        '<li><a href="docs/quickstart.html">Quickstart and Known Limits</a>'
        '<span class="dir-desc">Install, 15-minute walkthrough, FFI, sim, and caveats</span>'
        "</li>"
        '<li><a href="docs/reference.html">Language Reference</a>'
        '<span class="dir-desc">Current syntax, ownership, effects, builtins, and stdlib</span>'
        "</li>"
        '<li><a href="docs/threat_model.html">Threat Model and Trust Boundary</a>'
        '<span class="dir-desc">TCB inventory, Lean/cert verification, and rain audit</span>'
        "</li>"
        '<li><a href="docs/benchmarks.html">7-Language Benchmarks</a>'
        '<span class="dir-desc">Isolated VM comparisons vs C17, C++20, Rust, Zig, Go, Blood'
        "</span></li>"
        "</ul></div>"
        '<div class="dir-col"><h3>Governance and roadmaps</h3><ul class="dir-list">'
        '<li><a href="docs/charter.html">Rain Charter</a>'
        '<span class="dir-desc">Architectural pillars, non-goals, and pre-1.0 SemVer</span></li>'
        '<li><a href="docs/strategic_roadmap.html">Strategic Roadmap</a>'
        '<span class="dir-desc">Active 0.14+ phases, AX tooling, and ecosystem packages</span>'
        "</li>"
        '<li><a href="docs/roadmap.html">Remediation History</a>'
        '<span class="dir-desc">Completed 0.9 through 0.12 remediation record</span></li>'
        '<li><a href="docs/style.html">Rain TigerStyle</a>'
        '<span class="dir-desc">70-line C caps, 100-col limit, arenas, and assertions</span></li>'
        "</ul></div>"
        '<div class="dir-col"><h3>Live code indexes</h3><ul class="dir-list">'
        f'<li><a href="stdlib.html">Standard Library ({metrics["std_count"]} modules)</a>'
        f'<span class="dir-desc">Pure-Rain {html.escape(metrics["std_names"])}</span>'
        "</li>"
        f'<li><a href="workloads.html">Capstone Workloads ({metrics["workload_count"]} apps)</a>'
        '<span class="dir-desc">Edge Proxy, HTTP Gateway, Telemetry Node, RESP DB, Raft-Lite'
        "</span></li>"
        '<li><a href="docs/readme.html">Overview and CLI Guide</a>'
        '<span class="dir-desc">Local setup, CLI flags, verification commands, and status</span>'
        "</li>"
        "</ul></div></div></section></main>"
    )
