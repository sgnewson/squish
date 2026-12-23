#!/usr/bin/env python3
"""
Reference arbitrary-length squisher for SemanticTreeDocument JSON files.

Uses priority-guided frontier expansion across the semantic tree:
1. Starts at the root node at its lowest tier.
2. Repeatedly picks the highest-priority upgrade on the active frontier:
   - Upgrading a node's tier (title -> gist -> summary -> full), OR
   - Expanding a node into its children (initialized at their minimal tiers)
   subject to the target word (or token) budget.
3. Renders the resulting frontier in original document order.

Usage:
  python3 src/squish.py data/carnegie_tree_structural.json --target-words 500
  python3 src/squish.py data/carnegie_tree_structural.json --target-tokens 4000 --focus steel labor
"""

import argparse
import json
import math
from dataclasses import dataclass
from pathlib import Path

TIER_ORDER = ["title", "gist", "summary", "full"]


@dataclass
class FrontierItem:
    node: dict
    tier: str


def available_tiers(node: dict) -> list[str]:
    reps = node.get("representations", {})
    return [t for t in TIER_ORDER if t in reps and reps[t]["words"] > 0]


def tier_cost(node: dict, tier: str, unit: str) -> int:
    return node["representations"][tier][unit]


def node_priority(node: dict, delta_cost: int, focus_terms: set[str]) -> float:
    sq = node["squish"]
    salience = sq["salience"]
    redundancy = sq["redundancy"]
    boost = 1.0
    if focus_terms:
        haystack = (
            " ".join(sq.get("themes", []))
            + " "
            + " ".join(sq.get("entities", []))
            + " "
            + node.get("title", "")
        ).lower()
        hits = sum(1 for term in focus_terms if term in haystack)
        if hits > 0:
            boost += 0.6 * hits
    return (salience * (1.0 - 0.5 * redundancy) * boost) / math.log2(2.0 + max(1, delta_cost))


def squish_tree(doc: dict, target: int, unit: str = "words", focus_terms: set[str] | None = None) -> tuple[list[FrontierItem], int]:
    focus = {t.lower() for t in (focus_terms or set())}
    root = doc["root"]
    root_tiers = available_tiers(root)
    frontier: list[FrontierItem] = [FrontierItem(root, root_tiers[0])]
    current_cost = tier_cost(root, root_tiers[0], unit)

    while True:
        best_action = None
        best_score = -1.0

        for idx, item in enumerate(frontier):
            node = item.node
            tiers = available_tiers(node)
            cur_t_idx = tiers.index(item.tier)
            cur_c = tier_cost(node, item.tier, unit)

            # Option A: upgrade tier in-place
            if cur_t_idx + 1 < len(tiers):
                next_tier = tiers[cur_t_idx + 1]
                delta = tier_cost(node, next_tier, unit) - cur_c
                if current_cost + delta <= target:
                    score = node_priority(node, delta, focus)
                    if score > best_score:
                        best_score = score
                        best_action = ("upgrade", idx, next_tier, delta)

            # Option B: expand into children (at their lowest tier)
            children = node.get("children", [])
            if children:
                # Filter out droppable children only if needed, otherwise include all with valid tiers
                child_items = []
                child_cost = 0
                for ch in children:
                    ctiers = available_tiers(ch)
                    if not ctiers:
                        continue
                    # Skip editorial/illustration children under very tight budgets
                    if ch["squish"]["droppable"] and target < 3000 and ch["squish"]["salience"] < 0.5:
                        continue
                    child_items.append(FrontierItem(ch, ctiers[0]))
                    child_cost += tier_cost(ch, ctiers[0], unit)

                if child_items:
                    delta = child_cost - cur_c
                    if current_cost + delta <= target:
                        # Slightly favor structural descent so the output spreads across the whole book
                        score = node_priority(node, max(1, delta), focus) * 1.15
                        if score > best_score:
                            best_score = score
                            best_action = ("expand", idx, child_items, delta)

        if best_action is None:
            break

        kind = best_action[0]
        if kind == "upgrade":
            _, idx, next_tier, delta = best_action
            frontier[idx].tier = next_tier
            current_cost += delta
        else:
            _, idx, child_items, delta = best_action
            frontier[idx : idx + 1] = child_items
            current_cost += delta

    return frontier, current_cost


def render_frontier(frontier: list[FrontierItem]) -> str:
    lines: list[str] = []
    for item in frontier:
        n = item.node
        text = n["representations"][item.tier]["text"]
        ntype = n["node_type"]
        if ntype in ("book", "part", "chapter") and item.tier == "title":
            prefix = "#" * (n["depth"] + 1)
            lines.append(f"{prefix} {text}")
        elif ntype == "chapter":
            lines.append(f"## {n['title']}\n\n{text}")
        elif ntype == "part":
            lines.append(f"# {n['title']}\n\n{text}")
        else:
            lines.append(text)
    return "\n\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description="Squish a semantic tree document to an arbitrary length.")
    ap.add_argument("tree_json", type=Path, help="Path to semantic tree JSON")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--target-words", type=int, help="Target length in words")
    group.add_argument("--target-tokens", type=int, help="Target length in estimated tokens")
    ap.add_argument("--focus", nargs="*", default=[], help="Optional theme/entity focus terms")
    ap.add_argument("--stats-only", action="store_true", help="Print budget stats without full text")
    args = ap.parse_args()

    doc = json.loads(args.tree_json.read_text(encoding="utf-8"))
    unit = "words" if args.target_words is not None else "tokens"
    target = args.target_words if args.target_words is not None else args.target_tokens

    frontier, used = squish_tree(doc, target=target, unit=unit, focus_terms=set(args.focus))
    if args.stats_only:
        by_type = {}
        for item in frontier:
            k = f"{item.node['node_type']}:{item.tier}"
            by_type[k] = by_type.get(k, 0) + 1
        print(f"Target: {target} {unit} | Used: {used} {unit} ({used/target*100:.1f}%) | Frontier nodes: {len(frontier)}")
        print("Breakdown:", by_type)
    else:
        print(render_frontier(frontier))


if __name__ == "__main__":
    main()
