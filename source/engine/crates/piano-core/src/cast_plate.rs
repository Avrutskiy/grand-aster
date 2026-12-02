//! Vertical surface displacement of mass-normalised iron modes on the casting grid.
//! The built-in table comes from the plate solve. Solid tables use the same surface sampler.
use std::{collections::HashMap, sync::OnceLock};

pub(crate) struct Casting {
    nx: usize,
    ny: usize,
    pub a: f64,
    pub b: f64,
    pub hz: Vec<f32>,
    ports: Vec<f32>,
    area: Vec<f32>,
    modes: Vec<f32>,
    contact_rows: HashMap<(i64, i64), Vec<f32>>,
}

pub(crate) fn casting() -> &'static Casting {
    static DATA: OnceLock<Casting> = OnceLock::new();
    DATA.get_or_init(|| {
        let bytes: &[u8] = include_bytes!("../../../../model/cast_modes.bin");
        let mut words = bytes[..16]
            .chunks_exact(4)
            .map(|w| u32::from_le_bytes(w.try_into().unwrap()) as usize);
        let (nx, ny, count, columns) = (
            words.next().unwrap(),
            words.next().unwrap(),
            words.next().unwrap(),
            words.next().unwrap(),
        );
        let a = f64::from_le_bytes(bytes[16..24].try_into().unwrap());
        let b = f64::from_le_bytes(bytes[24..32].try_into().unwrap());
        let mut values = bytes[32..]
            .chunks_exact(4)
            .map(|w| f32::from_le_bytes(w.try_into().unwrap()));
        let hz = values.by_ref().take(count).collect();
        let ports = values.by_ref().take(columns).collect();
        let area = values.by_ref().take(nx * ny).collect();
        let modes: Vec<_> = values.collect();
        assert_eq!(modes.len(), count * (nx + 1) * (ny + 1));
        let mut contact_rows = HashMap::new();
        {
            let raw = include_bytes!("../../../../model/contacts.bin");
            let rows = u32::from_le_bytes(raw[0..4].try_into().unwrap()) as usize;
            assert_eq!(u32::from_le_bytes(raw[4..8].try_into().unwrap()) as usize, count);
            let start = 8 + 16 * rows;
            assert_eq!(raw.len(), start + 4 * count * rows);
            for (p, values) in raw[8..start].chunks_exact(16).zip(raw[start..].chunks_exact(4 * count)) {
                let x = f64::from_le_bytes(p[..8].try_into().unwrap());
                let y = f64::from_le_bytes(p[8..].try_into().unwrap());
                contact_rows.insert(Casting::contact_key(x, y), values.chunks_exact(4)
                    .map(|w| f32::from_le_bytes(w.try_into().unwrap())).collect());
            }
        }
        Casting {
            nx,
            ny,
            a,
            b,
            hz,
            ports,
            area,
            modes,
            contact_rows,
        }
    })
}

impl Casting {
    pub fn port(&self, y: f64) -> f64 {
        let c =
            (y / self.b * self.ports.len() as f64 - 0.5).clamp(0.0, (self.ports.len() - 1) as f64);
        let j = c.floor() as usize;
        let lo = f64::from(self.ports[j]);
        lo + c.fract() * (f64::from(self.ports[(j + 1).min(self.ports.len() - 1)]) - lo)
    }

    fn cell(&self, x: f64, y: f64) -> (usize, usize, f64, f64) {
        let u = (x / self.a * self.nx as f64).clamp(0.0, self.nx as f64);
        let v = (y / self.b * self.ny as f64).clamp(0.0, self.ny as f64);
        let i = (u as usize).min(self.nx - 1);
        let j = (v as usize).min(self.ny - 1);
        (i, j, u - i as f64, v - j as f64)
    }

    pub fn coverage(&self, x: f64, y: f64) -> f64 {
        let (i, j, _, _) = self.cell(x, y);
        self.area[i * self.ny + j] as f64
    }

    fn contact_key(x: f64, y: f64) -> (i64, i64) {
        ((x * 1.0e8).round() as i64, (y * 1.0e8).round() as i64)
    }

    pub fn shape(&self, mode: usize, x: f64, y: f64) -> f64 {
        if !self.contact_rows.is_empty() {
            if let Some(row) = self.contact_rows.get(&Self::contact_key(x, y)) {
                return f64::from(row[mode]);
            }
        }
        let (i, j, u, v) = self.cell(x, y);
        let stride = self.ny + 1;
        let at = (mode * (self.nx + 1) + i) * stride + j;
        let interp = |k| (1. - v) * f64::from(self.modes[k]) + v * f64::from(self.modes[k + 1]);
        (1. - u) * interp(at) + u * interp(at + stride)
    }
}
