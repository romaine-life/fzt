//! Tag search (Go: core/tags.go).

use serde::{Deserialize, Serialize};

use crate::gostr;
use crate::state::{Item, Match, State, TreeContext, TreeRow};

/// One query term in a tag search and the tags it matched: every tag that
/// starts with it. `tag` is the shortest, which Tab completes to.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct TagTerm {
    pub term: String,
    pub tag: String,
    #[serde(
        serialize_with = "crate::frame::nil_if_empty",
        deserialize_with = "crate::frame::empty_if_nil"
    )]
    pub tags: Vec<String>,
}

/// Whether the context's results come from a tag search.
pub fn tag_search_active(ctx: &TreeContext) -> bool {
    !ctx.tag_terms.is_empty() && !ctx.query.is_empty()
}

/// Whether a query typed now searches by tag: tag mode is on, or the scope
/// is inside a folder that searches by tag.
pub fn tag_search_on(s: &State) -> bool {
    if s.tag_mode {
        return true;
    }
    let ctx = s.top();
    ctx.scope.iter().any(|l| {
        l.parent_idx >= 0
            && (l.parent_idx as usize) < ctx.all_items.len()
            && ctx.all_items[l.parent_idx as usize].tag_default
    })
}

/// An item's tags and its own name, unless a tag already is its name.
fn search_tags(item: &Item) -> Vec<String> {
    let mut tags = item.tags.clone().unwrap_or_default();
    let name = item.name();
    if !item.fields.is_empty() && !name.is_empty() && !item.has_tag(name) {
        tags.push(name.to_string());
    }
    tags
}

fn has_search_tag(item: &Item, tag: &str) -> bool {
    search_tags(item).iter().any(|t| t == tag)
}

fn tag_vocabulary(ctx: &TreeContext, pool: &[usize]) -> Vec<String> {
    let mut seen = std::collections::HashSet::new();
    let mut vocab = Vec::new();
    for &i in pool {
        for tag in search_tags(&ctx.all_items[i]) {
            if seen.insert(tag.clone()) {
                vocab.push(tag);
            }
        }
    }
    vocab
}

fn tags_starting_with(
    term: &str,
    vocab: &[String],
    taken: &std::collections::HashSet<String>,
) -> Vec<String> {
    vocab
        .iter()
        .filter(|tag| {
            !taken.contains(*tag)
                && tag
                    .get(..term.len())
                    .is_some_and(|head| head.to_lowercase() == term.to_lowercase())
        })
        .cloned()
        .collect()
}

fn shortest_tag(tags: &[String]) -> String {
    let mut best = String::new();
    for tag in tags {
        if best.is_empty() || tag.len() < best.len() || (tag.len() == best.len() && *tag < best) {
            best = tag.clone();
        }
    }
    best
}

/// Keeps the pool items every query term matches; false, changing nothing,
/// when no pool item has tags or the query starts with ':'.
pub(crate) fn filter_by_tags(ctx: &mut TreeContext, pool: &[usize], query: &str) -> bool {
    if query.starts_with(':')
        || !pool.iter().any(|&i| {
            ctx.all_items[i]
                .tags
                .as_ref()
                .is_some_and(|t| !t.is_empty())
        })
    {
        return false;
    }
    let terms: Vec<&str> = query.split_whitespace().collect();
    let mut resolved = Vec::with_capacity(terms.len());
    let mut matching: Vec<usize> = pool.to_vec();
    let mut taken = std::collections::HashSet::new();
    let mut unresolved = false;
    for term in terms {
        let tags = tags_starting_with(term, &tag_vocabulary(ctx, &matching), &taken);
        resolved.push(TagTerm {
            term: term.to_string(),
            tag: shortest_tag(&tags),
            tags: tags.clone(),
        });
        if tags.is_empty() {
            unresolved = true;
            continue;
        }
        matching.retain(|&i| tags.iter().any(|t| has_search_tag(&ctx.all_items[i], t)));
        taken.extend(tags);
    }
    ctx.tag_terms = resolved;
    ctx.filtered = Vec::new();
    if unresolved {
        return true;
    }
    ctx.filtered = matching
        .into_iter()
        .map(|idx| Match {
            idx,
            match_indices: vec![Vec::new(); ctx.all_items[idx].fields.len()],
            ..Default::default()
        })
        .collect();
    true
}

/// A tag search's results as a flat list.
pub(crate) fn tag_result_rows(ctx: &TreeContext) -> Vec<TreeRow> {
    ctx.filtered
        .iter()
        .filter_map(|m| {
            let idx = ctx.find_in_all(m);
            (idx >= 0).then_some(TreeRow {
                idx: idx as usize,
                flat: true,
            })
        })
        .collect()
}

/// The query with its last term completed to its tag and a space, when Tab
/// changes it.
pub(crate) fn completed_tag_query(ctx: &TreeContext) -> Option<Vec<char>> {
    if !tag_search_active(ctx) {
        return None;
    }
    let last = ctx.tag_terms.last()?;
    let q = ctx.query_string();
    let cut = q.rfind(&last.term)?;
    if last.tag.is_empty() || cut + last.term.len() < q.len() {
        return None;
    }
    Some(format!("{}{} ", &q[..cut], last.tag).chars().collect())
}

/// Completes the query's last term to its tag; whether it changed.
pub(crate) fn complete_tag_term(ctx: &mut TreeContext) -> bool {
    match completed_tag_query(ctx) {
        Some(q) => {
            ctx.cursor = q.len() as isize;
            ctx.query = q;
            true
        }
        None => false,
    }
}

/// The rest of the tag the last term resolved to: the ghost Tab accepts.
pub fn tag_ghost(ctx: &TreeContext) -> String {
    if !tag_search_active(ctx) {
        return String::new();
    }
    let q = ctx.query_string();
    let Some(last) = ctx.tag_terms.last() else {
        return String::new();
    };
    if !q.ends_with(&last.term)
        || last.tag.len() <= last.term.len()
        || !last
            .tag
            .get(..last.term.len())
            .is_some_and(|head| head.to_lowercase() == last.term.to_lowercase())
    {
        return String::new();
    }
    gostr::byte_slice(&last.tag, last.term.len(), last.tag.len())
}
