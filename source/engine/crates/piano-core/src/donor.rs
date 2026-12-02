//! Registered CAD contacts. Plan coordinates are metres in the frame.
use std::sync::OnceLock;
pub const BOARD_OFFSET: f64 = -0.2;
pub fn routes() -> &'static [[f64;13]] {
    static DATA: OnceLock<Vec<[f64;13]>> = OnceLock::new();
    DATA.get_or_init(|| include_str!("../../../../model/donor_ports.txt").lines()
        .filter(|s| !s.starts_with('#') && !s.is_empty())
        .map(|s| s.split_whitespace().map(|x|x.parse().unwrap()).collect::<Vec<_>>().try_into().unwrap()).collect())
}
pub fn course(key:u8) -> &'static [[f64;13]] {
    let rows=routes();
    &rows[rows.partition_point(|r| r[0]<key as f64)..rows.partition_point(|r| r[0]<=key as f64)]
}
pub fn mean(key:u8, col:usize)->f64 {
    let rows=course(key);
    rows.iter().map(|r|r[col]).sum::<f64>()/rows.len() as f64
}
pub fn bridge(note:f64, main:bool)->(f64,f64) {
    let n=if main {note.clamp(41.,108.)} else {note.clamp(21.,40.)};
    let (a,b)=(n.floor() as u8,n.ceil() as u8);
    let at=|c| mean(a,c)+(mean(b,c)-mean(a,c))*n.fract();
    (at(4)+BOARD_OFFSET,at(5))
}
