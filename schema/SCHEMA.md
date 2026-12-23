# Semantic Tree Schema for Arbitrary-Length Squishing

This schema (`semantic-tree.schema.json`) models *Autobiography of Andrew Carnegie* (and other long-form books) as a **multi-resolution semantic tree** so that any target length $L$ (in words or tokens—from 50 words to the full ~110,000-word text) can be rendered deterministically without re-summarizing at query time.

## 1. Tree Hierarchy (6 Levels)

| Depth | `node_type` | Description | Typical Size |
| :---: | :--- | :--- | :--- |
| 0 | `book` | Root work (*Autobiography of Andrew Carnegie*) | ~110k words |
| 1 | `part` | Major divisions (`front_matter`, narrative life eras, `back_matter`) | 5k–30k words |
| 2 | `chapter` | Preface, Editor's Note, Chapters I–XXIX, Bibliography | 1.5k–6k words |
| 3 | `episode` | Cohesive semantic beats/scenes within a chapter (3–8 per chapter) | 300–1,200 words |
| 4 | `paragraph` / `blockquote` / `poem` / `illustration_ref` | Atomic EPUB content blocks | 15–250 words |
| 5 | `sentence` *(optional)* | Fine-grained extractive spans for exact budget hitting | 8–35 words |

**Why `episode` (depth 3) matters:** Carnegie's chapters are long continuous prose without subheadings. Inserting an `episode` layer bridges the gap between a 4,000-word chapter and 100-word paragraphs, preventing abrupt resolution jumps when squishing to intermediate budgets (e.g., 5,000–25,000 words).

## 2. Multi-Resolution Representations

Every node carries a `representations` object with discrete compression tiers:
- `title`: 3–12 words (micro-label / outline entry)
- `gist`: 1 sentence (~15–35 words)
- `summary`: 1 concise paragraph (~60–180 words)
- `full`: verbatim cleaned prose (leaf blocks)

Each tier stores precomputed `words`, `tokens`, and `method` (`original`, `extractive`, `abstractive`, `placeholder`).

## 3. Squishing Metadata (`squish`)

Each node stores signals that drive budget-constrained compression:
- `salience` (`0.0–1.0`): Intrinsic narrative/historical importance.
- `redundancy` (`0.0–1.0`): Overlap with other nodes (higher = compress/drop first).
- `discourse_role`: `thesis`, `turning_point`, `anecdote`, `character_portrait`, `philosophy`, `historical_context`, `primary_source`, `transition`, `illustration`, `editorial_note`.
- `droppable`: Whether the node can be omitted (`0` words) under extreme budgets.
- `dependency_ids`: Context prerequisites to pull in if this node is expanded.
- `entities` & `themes`: Enables **topic-weighted squishing** (boost salience of nodes matching user focus themes like `labor`, `steel`, `philanthropy`, `childhood`).
- `temporal_span`: Chronological anchors (`start_year`, `end_year`).

## 4. How Arbitrary-Length Squishing Works (Frontier Expansion)

Given a target budget $L$ (words or tokens):
1. Start with the **active frontier** at the root (`[book]`) rendered at its smallest tier (`gist` or `summary`).
2. Compute an **expansion priority score** for every expandable node on the frontier:
   $$\text{priority}(n) = \frac{\text{salience}(n) \cdot (1 - 0.5 \cdot \text{redundancy}(n)) \cdot \text{topic\_boost}(n)}{\log_2(2 + \Delta \text{cost}(n))}$$
3. Repeatedly pick the highest-priority node on the frontier that can upgrade:
   - Upgrade tier in-place (`title` $\to$ `gist` $\to$ `summary` $\to$ `full`), **or**
   - Replace the node with its `children` initialized at their minimal tiers (if the cost delta fits within remaining budget).
4. Stop when no valid upgrade fits within $L$ (optionally trimming the final frontier node at the sentence level to hit $L$ tightly).
5. Render the active frontier in **document order** (preserving original narrative flow and chapter headers).

## 5. Preprocessing Pipeline Stages

1. **`structural_only`** (implemented in `src/parse_epub.py`): Deterministically extracts the EPUB into `book -> part -> chapter -> episode (chunked) -> block`, strips PG boilerplate and inline page markers, links footnotes and illustrations, and computes exact word/token counts + extractive baseline gists.
2. **`segmented`**: Refines `episode` boundaries using semantic shift detection (embeddings or LLM boundary pass).
3. **`enriched`**: Populates abstractive `gist` and `summary` tiers bottom-up (leaf $\to$ episode $\to$ chapter $\to$ part $\to$ book) plus `salience`, `redundancy`, `discourse_role`, `entities`, and `themes`.
