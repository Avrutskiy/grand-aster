//! Reciprocal acoustic transfer tables for the registered Grand 161 recording pairs.
use crate::complex::C64;
use std::sync::OnceLock;

struct Field {
    nx: usize,
    ny: usize,
    nf: usize,
    a: f64,
    b: f64,
    df: f64,
    values: Vec<[f32; 2]>,
}

fn wide_field_bytes() -> &'static [u8] {
    include_bytes!("../../../../model/wide_air.bin")
}

pub(crate) fn fingerprint() -> u64 {
    static HASH: OnceLock<u64> = OnceLock::new();
    *HASH.get_or_init(|| {
        include_bytes!("cast_air.bin").iter().chain(include_bytes!("case_side.bin")).chain(wide_field_bytes())
            .fold(0xcbf2_9ce4_8422_2325, |h, b| {
                (h ^ u64::from(*b)).wrapping_mul(0x0000_0100_0000_01b3)
            })
    })
}

fn field(index:usize) -> &'static Field {
    static TABLE: [OnceLock<Field>;3] = [const { OnceLock::new() };3];
    TABLE[index].get_or_init(|| {
        let data:&[u8]=match index {0=>include_bytes!("cast_air.bin"),1=>include_bytes!("case_side.bin"),_=>wide_field_bytes()};
        let u = |i| u32::from_le_bytes(data[i..i + 4].try_into().unwrap()) as usize;
        let f = |i| f64::from_le_bytes(data[i..i + 8].try_into().unwrap());
        let values = data[36..]
            .chunks_exact(8)
            .map(|p| {
                [
                    f32::from_le_bytes(p[..4].try_into().unwrap()),
                    f32::from_le_bytes(p[4..].try_into().unwrap()),
                ]
            })
            .collect::<Vec<_>>();
        let (nx, ny, nf) = (u(0), u(4), u(8));
        assert_eq!(values.len(), 2 * nx * ny * nf);
        Field {
            nx,
            ny,
            nf,
            a: f(12),
            b: f(20),
            df: f(28),
            values,
        }
    })
}

#[derive(Clone, Copy, Debug)]
pub(crate) struct Sample {
    table:usize,
    start: usize,
    u: f32,
    v: f32,
}

impl Sample {
    pub fn at(x: f64, y: f64, mic: [f64; 3],registered:bool) -> Option<Self> {
        let side=[[0.70,-0.19,0.67],[1.00,-0.19,0.67]];
        let [case_side, rim]: [[[f64; 3]; 2]; 2] = include!("case_receivers.rs");
        let (index,channel)=if registered {
            if let Some(ch)=case_side.iter().position(|m|*m==mic){(1,ch)}
            else {(2,rim.iter().position(|m|*m==mic)?)}
        }else{(0,side.iter().position(|m|*m==mic)?)};
        let t=field(index);
        let grid = |x: f64, len: f64, n: usize| {
            let at = (x / len * (n - 1) as f64).clamp(0., (n - 1) as f64);
            let i = (at as usize).min(n - 2);
            (i, (at - i as f64) as f32)
        };
        let (i, u) = grid(x, t.a, t.nx);
        let (j, v) = grid(y, t.b, t.ny);
        Some(Self {
            table:index,
            start: ((channel * t.nx + i) * t.ny + j) * t.nf,
            u,
            v,
        })
    }

    pub fn transfer(self, w: f64) -> C64 {
        let t=field(self.table);
        let pos = w / (std::f64::consts::TAU * t.df);
        if pos <= 3. || pos >= (t.nf - 1) as f64 {
            return C64::ONE;
        }
        let idx = pos as usize;
        let f = (pos - idx as f64) as f32;
        let mut out = [0f32; 2];
        for (off, weight) in [
            (0, (1. - self.u) * (1. - self.v)),
            (t.nf, (1. - self.u) * self.v),
            (t.nf * t.ny, self.u * (1. - self.v)),
            (t.nf * (t.ny + 1), self.u * self.v),
        ] {
            let k = self.start + off + idx;
            for (j, a) in out.iter_mut().enumerate() {
                *a += weight * (t.values[k][j] + f * (t.values[k + 1][j] - t.values[k][j]));
            }
        }
        C64::new(f64::from(out[0]), f64::from(out[1]))
    }
}
