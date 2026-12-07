//! Fuzzy scoring (Go: core/scorer.go): the per-character match and the
//! three-tier item score.

const WORD_BOUNDARIES: &str = " /-_>";

/// Match quality in strict tiers, compared name first, then description,
/// then ancestor.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord)]
pub struct TieredScore {
    pub name: i64,
    pub desc: i64,
    pub ancestor: i64,
}

impl TieredScore {
    /// Whether `self` ranks below `other`.
    pub fn less(&self, other: &TieredScore) -> bool {
        self < other
    }
}

/// One fuzzy match: its score and the characters it matched.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct MatchResult {
    pub score: i64,
    pub indices: Vec<usize>,
}

/// How well `query` matches `text`, left to right: +1 a matched character,
/// +2 instead when it follows the last match, +3 at the start or after a
/// word boundary. None when the query can't be matched in full.
pub fn fuzzy_match(text: &str, query: &str) -> Option<MatchResult> {
    if query.is_empty() {
        return Some(MatchResult::default());
    }
    let text_runes = lower(text);
    let query_runes = lower(query);
    let orig: Vec<char> = text.chars().collect();

    let mut qi = 0;
    let mut score = 0;
    let mut last: isize = -1;
    let mut indices = Vec::new();
    let mut i = 0;
    while i < text_runes.len() && qi < query_runes.len() {
        if runes_match(text_runes[i], query_runes[qi]) {
            indices.push(i);
            score += if last == i as isize - 1 { 2 } else { 1 };
            if i == 0 || is_word_boundary(orig[i - 1]) {
                score += 3;
            }
            last = i as isize;
            qi += 1;
        }
        i += 1;
    }
    if qi < query_runes.len() {
        return None;
    }
    Some(MatchResult { score, indices })
}

/// A hyphen and a space count as the same character.
fn runes_match(t: char, q: char) -> bool {
    t == q || (is_hyphen_or_space(t) && is_hyphen_or_space(q))
}

fn is_hyphen_or_space(r: char) -> bool {
    r == '-' || r == ' '
}

/// Each character of s in lower case, one for one, so a match's positions are the text's.
fn lower(s: &str) -> Vec<char> {
    s.chars()
        .map(|c| c.to_lowercase().next().unwrap_or(c))
        .collect()
}

fn is_word_boundary(r: char) -> bool {
    r.is_whitespace() || WORD_BOUNDARIES.contains(r)
}

/// An item's score for a query across its fields: each whitespace-separated
/// term must match its name, a description or an ancestor's name, the
/// highest tier it can. None when a term matches nowhere.
pub fn score_item(
    fields: &[String],
    query: &str,
    search_cols: &[isize],
    ancestor_names: &[String],
) -> Option<(TieredScore, Vec<Vec<usize>>)> {
    let terms: Vec<&str> = query.split_whitespace().collect();
    if terms.is_empty() {
        return Some((TieredScore::default(), vec![Vec::new(); fields.len()]));
    }
    let mut indices: Vec<Vec<usize>> = vec![Vec::new(); fields.len()];
    let mut ts = TieredScore::default();
    for term in terms {
        let mut best_name = (0i64, 0usize, Vec::new());
        let mut best_desc = (0i64, 0usize, Vec::new());
        let mut best_ancestor = 0i64;
        for (i, field) in fields.iter().enumerate() {
            let Some(result) = fuzzy_match(field, term) else {
                continue;
            };
            if i == 0 && should_search(i, search_cols) {
                if result.score > best_name.0 {
                    best_name = (result.score, i, result.indices);
                }
            } else if i > 0 && result.score > best_desc.0 {
                best_desc = (result.score, i, result.indices);
            }
        }
        for name in ancestor_names {
            if let Some(result) = fuzzy_match(name, term)
                && result.score > best_ancestor
            {
                best_ancestor = result.score;
            }
        }
        if best_name.0 > 0 {
            ts.name += best_name.0;
            indices[best_name.1].extend(best_name.2);
        } else if best_desc.0 > 0 {
            ts.desc += best_desc.0;
            indices[best_desc.1].extend(best_desc.2);
        } else if best_ancestor > 0 {
            ts.ancestor += best_ancestor;
        } else {
            return None;
        }
    }
    Some((ts, indices))
}

/// Whether field `i` (0-based) is in the 1-based `search_cols`, all fields
/// when it is empty.
fn should_search(i: usize, search_cols: &[isize]) -> bool {
    search_cols.is_empty() || search_cols.iter().any(|&c| c - 1 == i as isize)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scores_as_documented() {
        // r at 0 (+2, as the cursor starts just before it, +3), e and p
        // consecutive (+2 each)
        assert_eq!(fuzzy_match("reply", "rep").unwrap().score, 9);
        assert!(fuzzy_match("reply", "x").is_none());
        // A typed hyphen matches a space.
        assert_eq!(
            fuzzy_match("string lab", "string-lab").unwrap().score,
            fuzzy_match("string lab", "string lab").unwrap().score
        );
    }

    #[test]
    fn name_outranks_description() {
        let a = TieredScore {
            name: 1,
            desc: 0,
            ancestor: 0,
        };
        let b = TieredScore {
            name: 0,
            desc: 50,
            ancestor: 50,
        };
        assert!(b.less(&a));
    }
}
