//! What Go wrote that fzt still reads as Go wrote it.

/// A Go string's bytes from `from` to `to`, read back as text the way Go's
/// JSON writes a string cut inside a character.
pub fn byte_slice(s: &str, from: usize, to: usize) -> String {
    String::from_utf8_lossy(&s.as_bytes()[from..to]).into_owned()
}
