use std::collections::HashMap;
use std::collections::hash_map::RandomState;
use std::hash::{BuildHasher, BuildHasherDefault, Hasher};
use std::time::Instant;

// 本基准专测 u64，标准库的 Hash for u64 调用 write_u64。
#[derive(Default)]
struct Mix64(u64);
impl Hasher for Mix64 {
    fn write(&mut self, _: &[u8]) { panic!("only u64 keys are supported"); }
    fn write_u64(&mut self, mut x: u64) {
        x = (x ^ (x >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
        x = (x ^ (x >> 27)).wrapping_mul(0x94d049bb133111eb);
        self.0 = x ^ (x >> 31);
    }
    fn finish(&self) -> u64 { self.0 }
}
struct Trace {
    keys: Vec<u64>, queries: Vec<u64>, hits: u64, checksum: u64,
}
fn bench<S: BuildHasher>(t: &Trace, warm: i32, rounds: i32, hasher: S) {
    let mut map = HashMap::with_capacity_and_hasher(t.keys.len(), hasher);
    for (i, k) in t.keys.iter().enumerate() { map.insert(*k, i as u64 + 1); }
    for r in -warm..rounds {
        let (mut hits, mut sum) = (0u64, 0u64);
        let start = Instant::now();
        for k in &t.queries {
            let v = map.get(k).copied().unwrap_or(0);
            hits += u64::from(v != 0);
            sum = sum.wrapping_add(v);
        }
        let ns = start.elapsed().as_nanos() as f64;
        assert_eq!((hits, sum), (t.hits, t.checksum));
        if r >= 0 { println!("{r},{:.3},{hits},{sum},{}", ns / t.queries.len() as f64, map.capacity()); }
    }
}
fn main() {
    let a: Vec<_> = std::env::args().collect();
    assert_eq!(a.len(), 5, "rust_map MODE TRACE WARMUP ROUNDS");
    let text = std::fs::read_to_string(&a[2]).unwrap();
    let mut words = text.split_ascii_whitespace();
    assert_eq!(words.next(), Some("SWISS1"));
    let n: usize = words.next().unwrap().parse().unwrap();
    let q: usize = words.next().unwrap().parse().unwrap();
    let hits = words.next().unwrap().parse().unwrap();
    let checksum = words.next().unwrap().parse().unwrap();
    let mut read = |count| (0..count).map(|_| u64::from_str_radix(words.next().unwrap(), 16).unwrap()).collect();
    let t = Trace { keys: read(n), queries: read(q), hits, checksum };
    let warm = a[3].parse().unwrap();
    let rounds = a[4].parse().unwrap();
    assert!(warm >= 0 && rounds > 0 && n > 0 && q > 0);
    match a[1].as_str() {
        "rust-default" => bench(&t, warm, rounds, RandomState::new()),
        "rust-mix" => bench(&t, warm, rounds, BuildHasherDefault::<Mix64>::default()),
        _ => panic!("unknown mode"),
    }
}
