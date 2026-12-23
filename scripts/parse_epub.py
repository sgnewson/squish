#!/usr/bin/env python3
"""
Parse Project Gutenberg EPUB3 of *Autobiography of Andrew Carnegie* (pg17976)
into the multi-resolution semantic tree JSON format defined by
schema/semantic-tree.schema.json.

Stage 1 output (`enrichment_status: "structural_only"`):
- Extracts all 31 illustrations + cover to data/assets/
- Strips Project Gutenberg header/footer boilerplate, TOC, and Index
- Preserves original print page markers as provenance (`page_start`/`page_end`)
- Resolves inline footnote references (`[1]`..`[80]`) into sidecar `footnotes`
- Groups chapters into semantic Parts and contiguous ~600-word Episodes
- Populates extractive baseline `title`/`gist`/`summary` tiers and exact word/token counts
"""

import json
import math
import os
import re
import zipfile
import xml.etree.ElementTree as ET
from pathlib import Path

NS = {"xhtml": "http://www.w3.org/1999/xhtml"}

ROMAN_MAP = {
    "I": 1, "II": 2, "III": 3, "IV": 4, "V": 5, "VI": 6, "VII": 7,
    "VIII": 8, "IX": 9, "X": 10, "XI": 11, "XII": 12, "XIII": 13,
    "XIV": 14, "XV": 15, "XVI": 16, "XVII": 17, "XVIII": 18, "XIX": 19,
    "XX": 20, "XXI": 21, "XXII": 22, "XXIII": 23, "XXIV": 24, "XXV": 25,
    "XXVI": 26, "XXVII": 27, "XXVIII": 28, "XXIX": 29,
}

PARTS_SPEC = [
    ("part-0-front", "Front Matter", 0.45, True, {"PREFACE", "EDITOR'S NOTE"}),
    ("part-1-origins", "Part I: Scotland, Pittsburgh, and Early Work (Ch. I–VI)", 0.85, False, set(range(1, 7))),
    ("part-2-enterprise", "Part II: Railroads, Civil War, and the Rise of Steel (Ch. VII–XIII)", 0.92, False, set(range(7, 14))),
    ("part-3-empire-labor", "Part III: Industry, Labor, and the Gospel of Wealth (Ch. XIV–XXI)", 0.95, False, set(range(14, 22))),
    ("part-4-statesmen", "Part IV: Thinkers, Statesmen, and World Affairs (Ch. XXII–XXIX)", 0.78, False, set(range(22, 30))),
    ("part-5-back", "Back Matter", 0.20, True, {"BIBLIOGRAPHY"}),
]

SKIP_SECTIONS = {
    "CONTENTS",
    "ILLUSTRATIONS",
    "AUTOBIOGRAPHY",
    "BIBLIOGRAPHY AND INDEX",
    "INDEX",
    "FOOTNOTES",
}


def count_words(text: str) -> int:
    return len(re.findall(r"\b[\w'-]+\b", text))


def estimate_tokens(text: str) -> int:
    """Fast deterministic token estimate (~1.33 tokens per word)."""
    w = count_words(text)
    return max(1, math.ceil(w * 1.33)) if w > 0 else 0


def make_tier(text: str, method: str = "original") -> dict:
    clean = " ".join(text.split())
    return {
        "text": clean,
        "words": count_words(clean),
        "tokens": estimate_tokens(clean),
        "method": method,
    }


def first_sentence(text: str, max_words: int = 35) -> str:
    clean = " ".join(text.split())
    if not clean:
        return ""
    # Split on sentence boundary while avoiding common abbreviations like Mr., Mrs., St., Dr.
    parts = re.split(r"(?<!\bMr)(?<!\bMrs)(?<!\bDr)(?<!\bSt)(?<!\bCol)(?<!\bHon)(?<=[.!?])\s+", clean)
    sent = parts[0] if parts else clean
    words = sent.split()
    if len(words) > max_words:
        sent = " ".join(words[:max_words]).rstrip(",;:") + "…"
    return sent


def extract_clean_text_and_meta(el: ET.Element, current_page: list[str | None]) -> tuple[str, list[str]]:
    """
    Recursively extract text from an XHTML element while:
    - Stripping <span class="x-ebookmaker-pageno"> and updating current_page[0]
    - Recording footnote references <a class="fnanchor ..."> as 'fn-N' and omitting bracketed marker
    - Preserving line breaks inside poems
    """
    fn_refs: list[str] = []
    chunks: list[str] = []

    def walk(node: ET.Element):
        tag = node.tag.split("}")[-1]
        cls = node.attrib.get("class", "")

        if tag == "span" and "x-ebookmaker-pageno" in cls:
            # Capture original print page number if present in title or child <a>
            a = node.find("xhtml:a", NS)
            pno = None
            if a is not None:
                pno = a.attrib.get("title") or a.attrib.get("id")
            if pno:
                current_page[0] = pno.strip()
            if node.tail:
                chunks.append(node.tail)
            return

        if tag == "a" and "fnanchor" in cls:
            label = "".join(node.itertext()).strip().strip("[]")
            if label.isdigit():
                fn_refs.append(f"fn-{label}")
            if node.tail:
                chunks.append(node.tail)
            return

        if tag == "br":
            chunks.append("\n")
            if node.tail:
                chunks.append(node.tail)
            return

        if node.text:
            chunks.append(node.text)
        for child in node:
            walk(child)
        if node.tail:
            chunks.append(node.tail)

    walk(el)
    raw = "".join(chunks)
    # Normalize whitespace per line
    lines = [" ".join(line.split()) for line in raw.splitlines()]
    text = "\n".join(l for l in lines if l)
    return text, fn_refs


def parse_footnotes(z: zipfile.ZipFile) -> dict[str, dict]:
    footnotes: dict[str, dict] = {}
    root = ET.fromstring(z.read("OEBPS/2447620576994720915_17976-h-5.htm.xhtml"))
    body = root.find("xhtml:body", NS)
    if body is None:
        return footnotes

    for el in body.iter():
        tag = el.tag.split("}")[-1]
        cls = el.attrib.get("class", "")
        if tag == "div" and "footnote" in cls:
            full_text = " ".join("".join(el.itertext()).split())
            m = re.match(r"^\[(\d+)\]\s*(.*)$", full_text)
            if m:
                num, body_text = m.group(1), m.group(2)
                fid = f"fn-{num}"
                footnotes[fid] = {
                    "id": fid,
                    "label": f"[{num}]",
                    "text": body_text,
                    "words": count_words(body_text),
                    "tokens": estimate_tokens(body_text),
                    "epub_href": "OEBPS/2447620576994720915_17976-h-5.htm.xhtml",
                }
    return footnotes


def extract_assets(z: zipfile.ZipFile, assets_dir: Path) -> dict[str, str]:
    assets_dir.mkdir(parents=True, exist_ok=True)
    mapping: dict[str, str] = {}
    for name in z.namelist():
        if name.startswith("OEBPS/") and (name.endswith(".jpg") or name.endswith(".png")):
            fname = os.path.basename(name)
            out_path = assets_dir / fname
            out_path.write_bytes(z.read(name))
            mapping[fname] = f"data/assets/{fname}"
    return mapping


def build_tree(epub_path: Path, assets_dir: Path) -> dict:
    with zipfile.ZipFile(epub_path) as z:
        asset_map = extract_assets(z, assets_dir)
        footnotes = parse_footnotes(z)

        illustrations: dict[str, dict] = {}
        img_counter = 0

        # Parse all narrative XHTML files (h-0 through h-4; h-5 is footnotes, h-6 is PG license)
        xhtml_files = [
            f"OEBPS/2447620576994720915_17976-h-{i}.htm.xhtml" for i in range(5)
        ]

        # Collect flat chapters: list of dicts
        chapters: list[dict] = []
        current_chap: dict | None = None
        current_page: list[str | None] = [None]
        skipping = True  # skip title page & PG header until PREFACE
        pending_img_id: str | None = None
        global_order = 0

        for xf in xhtml_files:
            root = ET.fromstring(z.read(xf))
            body = root.find("xhtml:body", NS)
            if body is None:
                continue

            children = list(body)
            idx = 0
            while idx < len(children):
                el = children[idx]
                tag = el.tag.split("}")[-1]
                cls = el.attrib.get("class", "")
                eid = el.attrib.get("id")

                # Skip Project Gutenberg boilerplate header/footer
                if tag in ("header", "footer") or "pg-boilerplate" in cls:
                    idx += 1
                    continue

                if tag == "h2":
                    heading = " ".join("".join(el.itertext()).split()).strip()
                    if heading in SKIP_SECTIONS:
                        skipping = True
                        current_chap = None
                        idx += 1
                        continue

                    if heading in ("PREFACE", "EDITOR'S NOTE", "BIBLIOGRAPHY"):
                        skipping = False
                        global_order += 1
                        current_chap = {
                            "key": heading,
                            "chapter_number": None,
                            "title": heading.title(),
                            "epub_href": xf,
                            "element_id": eid,
                            "order_index": global_order,
                            "page_start": current_page[0],
                            "page_end": current_page[0],
                            "blocks": [],
                        }
                        chapters.append(current_chap)
                        idx += 1
                        continue

                    m = re.match(r"^CHAPTER\s+([IVXLCDM]+)$", heading)
                    if m:
                        skipping = False
                        chap_num = ROMAN_MAP[m.group(1)]
                        subtitle = ""
                        # Look ahead for h3 chapter subtitle
                        if idx + 1 < len(children) and children[idx + 1].tag.split("}")[-1] == "h3":
                            subtitle = " ".join("".join(children[idx + 1].itertext()).split()).strip()
                            idx += 1
                        full_title = f"Chapter {chap_num}: {subtitle.title()}" if subtitle else f"Chapter {chap_num}"
                        global_order += 1
                        current_chap = {
                            "key": chap_num,
                            "chapter_number": chap_num,
                            "title": full_title,
                            "epub_href": xf,
                            "element_id": eid,
                            "order_index": global_order,
                            "page_start": current_page[0],
                            "page_end": current_page[0],
                            "blocks": [],
                        }
                        chapters.append(current_chap)
                        idx += 1
                        continue

                if skipping or current_chap is None:
                    idx += 1
                    continue

                # Check for images inside this element
                imgs = list(el.iter("{http://www.w3.org/1999/xhtml}img"))
                if imgs:
                    for im in imgs:
                        src = os.path.basename(im.attrib.get("src", ""))
                        if src in asset_map:
                            img_counter += 1
                            iid = f"img-{img_counter:02d}"
                            alt = im.attrib.get("alt", "").strip()
                            illustrations[iid] = {
                                "id": iid,
                                "asset_path": asset_map[src],
                                "caption": alt,
                                "page": current_page[0],
                                "epub_href": xf,
                            }
                            pending_img_id = iid
                    idx += 1
                    continue

                # Extract content blocks
                if tag in ("p", "div"):
                    block_type = "paragraph"
                    discourse_role = "unclassified"
                    if tag == "div":
                        if "poem" in cls:
                            block_type = "poem"
                            discourse_role = "primary_source"
                        elif "blockquot" in cls:
                            block_type = "blockquote"
                            discourse_role = "primary_source"
                        else:
                            # Skip structural wrappers with no direct text or handled elsewhere
                            idx += 1
                            continue

                    page_before = current_page[0]
                    text, fn_refs = extract_clean_text_and_meta(el, current_page)
                    page_after = current_page[0]

                    if not text.strip():
                        idx += 1
                        continue

                    # If previous element was an image and this is a short ALL-CAPS caption, attach it
                    if pending_img_id and len(text.split()) <= 18 and text == text.upper():
                        illustrations[pending_img_id]["caption"] = text.strip()
                        global_order += 1
                        current_chap["blocks"].append({
                            "node_type": "illustration_ref",
                            "text": f"[Illustration: {text.strip()}]",
                            "discourse_role": "illustration",
                            "illustration_id": pending_img_id,
                            "fn_refs": [],
                            "epub_href": xf,
                            "element_id": eid,
                            "page_start": page_before,
                            "page_end": page_after,
                            "order_index": global_order,
                        })
                        pending_img_id = None
                        idx += 1
                        continue
                    elif pending_img_id:
                        # Emit illustration ref even if no caption followed
                        global_order += 1
                        cap = illustrations[pending_img_id]["caption"] or pending_img_id
                        current_chap["blocks"].append({
                            "node_type": "illustration_ref",
                            "text": f"[Illustration: {cap}]",
                            "discourse_role": "illustration",
                            "illustration_id": pending_img_id,
                            "fn_refs": [],
                            "epub_href": xf,
                            "element_id": eid,
                            "page_start": page_before,
                            "page_end": page_after,
                            "order_index": global_order,
                        })
                        pending_img_id = None

                    global_order += 1
                    if current_chap["page_start"] is None and page_before:
                        current_chap["page_start"] = page_before
                    if page_after:
                        current_chap["page_end"] = page_after

                    current_chap["blocks"].append({
                        "node_type": block_type,
                        "text": text,
                        "discourse_role": discourse_role,
                        "illustration_id": None,
                        "fn_refs": fn_refs,
                        "epub_href": xf,
                        "element_id": eid,
                        "page_start": page_before,
                        "page_end": page_after,
                        "order_index": global_order,
                    })

                idx += 1

    # Assemble hierarchical SemanticNode tree: book -> part -> chapter -> episode -> block
    total_nodes = 1  # book root
    total_blocks = 0

    def chunk_blocks_into_episodes(chap_id: str, blocks: list[dict], target_ep_words: int = 650) -> list[dict]:
        """Group contiguous chapter blocks into balanced ~650-word episodes (baseline before semantic segmentation)."""
        nonlocal total_nodes, total_blocks
        if not blocks:
            return []

        episodes_raw: list[list[dict]] = []
        buf: list[dict] = []
        buf_words = 0
        for b in blocks:
            bw = count_words(b["text"])
            if buf and buf_words + bw > target_ep_words and buf_words >= 280:
                episodes_raw.append(buf)
                buf = [b]
                buf_words = bw
            else:
                buf.append(b)
                buf_words += bw
        if buf:
            # Merge tiny trailing episode into previous if very short
            if len(episodes_raw) >= 1 and buf_words < 180:
                episodes_raw[-1].extend(buf)
            else:
                episodes_raw.append(buf)

        episode_nodes = []
        for ep_idx, ep_blocks in enumerate(episodes_raw, start=1):
            ep_id = f"{chap_id}.ep-{ep_idx:02d}"
            block_nodes = []
            ep_words = 0
            ep_tokens = 0
            ep_fn_refs: list[str] = []

            for b_idx, b in enumerate(ep_blocks, start=1):
                b_id = f"{ep_id}.b-{b_idx:03d}"
                full_tier = make_tier(b["text"], method="original")
                gist_text = first_sentence(b["text"], max_words=30)
                gist_tier = make_tier(gist_text, method="extractive")

                is_ill = b["node_type"] == "illustration_ref"
                salience = 0.25 if is_ill else (0.55 if b["node_type"] in ("poem", "blockquote") else 0.65)
                b_node = {
                    "id": b_id,
                    "node_type": b["node_type"],
                    "depth": 4,
                    "title": first_sentence(b["text"], max_words=10),
                    "chapter_number": None,
                    "representations": {
                        "gist": gist_tier,
                        "full": full_tier,
                    },
                    "budget": {
                        "subtree_words": full_tier["words"],
                        "subtree_tokens": full_tier["tokens"],
                        "min_words": gist_tier["words"],
                        "min_tokens": gist_tier["tokens"],
                    },
                    "squish": {
                        "salience": salience,
                        "redundancy": 0.2 if is_ill else 0.1,
                        "discourse_role": b["discourse_role"],
                        "droppable": True,
                        "dependency_ids": [],
                        "entities": [],
                        "themes": [],
                        "temporal_span": None,
                    },
                    "source": {
                        "epub_href": b["epub_href"],
                        "element_id": b["element_id"],
                        "page_start": b["page_start"],
                        "page_end": b["page_end"],
                        "order_index": b["order_index"],
                    },
                    "footnote_refs": b["fn_refs"],
                    "illustration_id": b["illustration_id"],
                    "children": [],
                }
                block_nodes.append(b_node)
                ep_words += full_tier["words"]
                ep_tokens += full_tier["tokens"]
                ep_fn_refs.extend(b["fn_refs"])
                total_nodes += 1
                total_blocks += 1

            # Baseline extractive episode gist & summary from opening/closing blocks
            prose_blocks = [b for b in ep_blocks if b["node_type"] != "illustration_ref"]
            ep_gist_txt = first_sentence(prose_blocks[0]["text"], max_words=32) if prose_blocks else ep_blocks[0]["text"]
            ep_sum_parts = [first_sentence(b["text"], max_words=28) for b in prose_blocks[:3]]
            ep_sum_txt = " ".join(p for p in ep_sum_parts if p)

            ep_title = f"Episode {ep_idx}: {first_sentence(ep_gist_txt, max_words=8)}"
            title_tier = make_tier(ep_title, method="extractive")
            gist_tier = make_tier(ep_gist_txt, method="extractive")
            sum_tier = make_tier(ep_sum_txt, method="extractive")

            ep_node = {
                "id": ep_id,
                "node_type": "episode",
                "depth": 3,
                "title": ep_title,
                "chapter_number": None,
                "representations": {
                    "title": title_tier,
                    "gist": gist_tier,
                    "summary": sum_tier,
                },
                "budget": {
                    "subtree_words": ep_words,
                    "subtree_tokens": ep_tokens,
                    "min_words": title_tier["words"],
                    "min_tokens": title_tier["tokens"],
                },
                "squish": {
                    "salience": 0.70,
                    "redundancy": 0.15,
                    "discourse_role": "unclassified",
                    "droppable": True,
                    "dependency_ids": [],
                    "entities": [],
                    "themes": [],
                    "temporal_span": None,
                },
                "source": {
                    "epub_href": ep_blocks[0]["epub_href"],
                    "element_id": ep_blocks[0]["element_id"],
                    "page_start": ep_blocks[0]["page_start"],
                    "page_end": ep_blocks[-1]["page_end"],
                    "order_index": ep_blocks[0]["order_index"],
                },
                "footnote_refs": sorted(set(ep_fn_refs)),
                "illustration_id": None,
                "children": block_nodes,
            }
            episode_nodes.append(ep_node)
            total_nodes += 1
        return episode_nodes

    part_nodes = []
    chap_by_key = {c["key"]: c for c in chapters}
    book_words = 0
    book_tokens = 0
    chapter_count = 0

    for part_idx, (part_id, part_title, part_salience, part_droppable, keys) in enumerate(PARTS_SPEC):
        # Preserve original book order for chapters belonging to this part
        part_chaps = [c for c in chapters if c["key"] in keys]
        chap_nodes = []
        p_words = 0
        p_tokens = 0

        for c in part_chaps:
            chapter_count += 1
            if c["chapter_number"] is not None:
                c_id = f"book.{part_id}.ch-{c['chapter_number']:02d}"
            else:
                slug = re.sub(r"[^a-z0-9]+", "-", c["key"].lower()).strip("-")
                c_id = f"book.{part_id}.{slug}"

            ep_nodes = chunk_blocks_into_episodes(c_id, c["blocks"])
            c_words = sum(e["budget"]["subtree_words"] for e in ep_nodes)
            c_tokens = sum(e["budget"]["subtree_tokens"] for e in ep_nodes)

            # Extractive chapter gist & summary
            c_gist_src = ep_nodes[0]["representations"]["gist"]["text"] if ep_nodes else c["title"]
            c_sum_src = " ".join(e["representations"]["gist"]["text"] for e in ep_nodes[:4])

            t_tier = make_tier(c["title"], method="original")
            g_tier = make_tier(f"{c['title']} — {c_gist_src}", method="extractive")
            s_tier = make_tier(c_sum_src or c["title"], method="extractive")

            is_editorial = c["chapter_number"] is None
            c_node = {
                "id": c_id,
                "node_type": "chapter",
                "depth": 2,
                "title": c["title"],
                "chapter_number": c["chapter_number"],
                "representations": {
                    "title": t_tier,
                    "gist": g_tier,
                    "summary": s_tier,
                },
                "budget": {
                    "subtree_words": c_words,
                    "subtree_tokens": c_tokens,
                    "min_words": t_tier["words"],
                    "min_tokens": t_tier["tokens"],
                },
                "squish": {
                    "salience": 0.40 if is_editorial else part_salience,
                    "redundancy": 0.15,
                    "discourse_role": "editorial_note" if is_editorial else "unclassified",
                    "droppable": is_editorial,
                    "dependency_ids": [],
                    "entities": [],
                    "themes": [],
                    "temporal_span": None,
                },
                "source": {
                    "epub_href": c["epub_href"],
                    "element_id": c["element_id"],
                    "page_start": c["page_start"],
                    "page_end": c["page_end"],
                    "order_index": c["order_index"],
                },
                "footnote_refs": [],
                "illustration_id": None,
                "children": ep_nodes,
            }
            chap_nodes.append(c_node)
            p_words += c_words
            p_tokens += c_tokens
            total_nodes += 1

        if not chap_nodes:
            continue

        p_t_tier = make_tier(part_title, method="original")
        p_g_tier = make_tier(
            f"{part_title}: covers " + ", ".join(c["title"] for c in chap_nodes) + ".",
            method="extractive",
        )
        p_s_tier = make_tier(
            " ".join(c["representations"]["gist"]["text"] for c in chap_nodes[:4]),
            method="extractive",
        )

        part_node = {
            "id": f"book.{part_id}",
            "node_type": "part",
            "depth": 1,
            "title": part_title,
            "chapter_number": None,
            "representations": {
                "title": p_t_tier,
                "gist": p_g_tier,
                "summary": p_s_tier,
            },
            "budget": {
                "subtree_words": p_words,
                "subtree_tokens": p_tokens,
                "min_words": p_t_tier["words"],
                "min_tokens": p_t_tier["tokens"],
            },
            "squish": {
                "salience": part_salience,
                "redundancy": 0.1,
                "discourse_role": "editorial_note" if part_droppable else "historical_context",
                "droppable": part_droppable,
                "dependency_ids": [],
                "entities": [],
                "themes": [],
                "temporal_span": None,
            },
            "source": {
                "epub_href": chap_nodes[0]["source"]["epub_href"],
                "element_id": chap_nodes[0]["source"]["element_id"],
                "page_start": chap_nodes[0]["source"]["page_start"],
                "page_end": chap_nodes[-1]["source"]["page_end"],
                "order_index": part_idx,
            },
            "footnote_refs": [],
            "illustration_id": None,
            "children": chap_nodes,
        }
        part_nodes.append(part_node)
        book_words += p_words
        book_tokens += p_tokens
        total_nodes += 1

    book_title = "Autobiography of Andrew Carnegie"
    book_gist = (
        "Andrew Carnegie's 1920 memoir tracing his rise from a Scottish weaver's son in Dunfermline "
        "to railroad superintendent, steel industrialist, labor-relations protagonist, and philanthropist."
    )
    book_summary = (
        "Written in his later years and edited posthumously by John C. Van Dyke, the Autobiography of Andrew Carnegie "
        "recounts Carnegie's childhood in Scotland, emigration to Pittsburgh, early work in cotton mills, telegraphy, "
        "and the Pennsylvania Railroad, his Civil War service, and his ventures in bridge-building, iron, and Bessemer steel. "
        "The second half reflects on his partners, marriage, the Homestead Strike, labor relations, the Gospel of Wealth, "
        "his philanthropic trusts and libraries, and friendships with British and American thinkers and statesmen."
    )

    root_node = {
        "id": "book",
        "node_type": "book",
        "depth": 0,
        "title": book_title,
        "chapter_number": None,
        "representations": {
            "title": make_tier(book_title, method="original"),
            "gist": make_tier(book_gist, method="abstractive"),
            "summary": make_tier(book_summary, method="abstractive"),
        },
        "budget": {
            "subtree_words": book_words,
            "subtree_tokens": book_tokens,
            "min_words": count_words(book_title),
            "min_tokens": estimate_tokens(book_title),
        },
        "squish": {
            "salience": 1.0,
            "redundancy": 0.0,
            "discourse_role": "thesis",
            "droppable": False,
            "dependency_ids": [],
            "entities": ["Andrew Carnegie"],
            "themes": ["memoir", "industry", "steel", "railroads", "labor", "philanthropy"],
            "temporal_span": {"start_year": 1835, "end_year": 1919, "approximate": False},
        },
        "source": {
            "epub_href": "OEBPS/2447620576994720915_17976-h-0.htm.xhtml",
            "element_id": "pgepubid00000",
            "page_start": None,
            "page_end": None,
            "order_index": 0,
        },
        "footnote_refs": [],
        "illustration_id": None,
        "children": part_nodes,
    }

    return {
        "schema_version": "1.0.0",
        "book_id": "pg17976",
        "metadata": {
            "title": book_title,
            "author": "Andrew Carnegie",
            "editor": "John C. Van Dyke",
            "publication_year": 1920,
            "language": "en",
            "source_file": str(epub_path),
            "source_url": "https://www.gutenberg.org/ebooks/17976",
            "enrichment_status": "structural_only",
        },
        "stats": {
            "total_nodes": total_nodes,
            "chapter_count": chapter_count,
            "block_count": total_blocks,
            "footnote_count": len(footnotes),
            "illustration_count": len(illustrations),
            "total_words": book_words,
            "estimated_tokens": book_tokens,
        },
        "root": root_node,
        "footnotes": footnotes,
        "illustrations": illustrations,
    }


def main():
    base = Path(__file__).resolve().parent.parent
    epub_path = base / "raw" / "pg17976-images-3.epub"
    assets_dir = base / "data" / "assets"
    out_path = base / "data" / "carnegie_tree_structural.json"

    doc = build_tree(epub_path, assets_dir)
    out_path.write_text(json.dumps(doc, indent=2, ensure_ascii=False), encoding="utf-8")

    s = doc["stats"]
    print(f"Wrote {out_path} ({out_path.stat().st_size / 1024:.1f} KB)")
    print(f"  Chapters:      {s['chapter_count']}")
    print(f"  Total nodes:   {s['total_nodes']}")
    print(f"  Leaf blocks:   {s['block_count']}")
    print(f"  Footnotes:     {s['footnote_count']}")
    print(f"  Illustrations: {s['illustration_count']}")
    print(f"  Total words:   {s['total_words']:,}")
    print(f"  Est. tokens:   {s['estimated_tokens']:,}")


if __name__ == "__main__":
    main()
