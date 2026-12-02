//! Redistribute a part of the equivalent plate onto six explicit cast T-bars.
//! Same integrated mass and directional bending stiffness as their smeared control.
use super::Soundboard;
use std::f64::consts::PI;
impl Soundboard {
    pub(super) fn redistribute_struts(
        &self,
        k: &mut [f64],
        m: &mut [f64],
        lines: &[[(f64, f64); 2]],
    ) {
        let p = &self.params;
        let outline = self.outline.as_ref().unwrap();
        let size = self.basis.len();
        let norm = 2.0 / (p.rho_h * p.a * p.b).sqrt();
        // Section dimensions from the source model's visual cast-iron struts.
        let (web, flange, cap, height) = (0.011_f64, 0.019_f64, 0.005_f64, 0.045_f64);
        let h = height - cap;
        let section = web * h + flange * cap;
        let center = (web * h * h * 0.5 + flange * cap * (h + cap * 0.5)) / section;
        let inertia = web * h.powi(3) / 12.
            + web * h * (h * 0.5 - center).powi(2)
            + flange * cap.powi(3) / 12.
            + flange * cap * (h + cap * 0.5 - center).powi(2);
        let (line_mass, ei) = (7200. * section, 110e9 * inertia);
        let nx = (p.a / 0.04).ceil() as usize;
        let ny = (p.b / 0.04).ceil() as usize;
        let dx = p.a / nx as f64;
        let dy = p.b / ny as f64;
        let mut grid = Vec::new();
        for i in 0..nx {
            for j in 0..ny {
                let x = (i as f64 + 0.5) * dx;
                let y = (j as f64 + 0.5) * dy;
                let area = dx * dy * outline.coverage(x, y, dx, dy);
                if area > 0. {
                    grid.push((x, y, area));
                }
            }
        }
        let area: f64 = grid.iter().map(|g| g.2).sum();
        let mut sampled = Vec::new();
        for &[start, end] in lines {
            let delta = (end.0 - start.0, end.1 - start.1);
            let len = delta.0.hypot(delta.1);
            let (tx, ty) = (delta.0 / len, delta.1 / len);
            let n = (len / 0.017).ceil() as usize;
            let ds = len / n as f64;
            let mut locations = Vec::new();
            for j in 0..n {
                let t = (j as f64 + 0.5) / n as f64;
                let x = start.0 + t * delta.0;
                let y = start.1 + t * delta.1;
                if outline.contains(x, y) {
                    locations.push((x, y, ds));
                }
            }
            if locations.is_empty() {
                continue;
            }
            let used = locations.len() as f64 * ds;
            let first = locations.first().unwrap();
            let last = locations.last().unwrap();
            sampled.push((first.0, first.1, last.0, last.1, used));
            locations.extend(grid.iter().map(|&(x, y, a)| (x, y, -used * a / area)));
            let mut disp = vec![0.; size];
            let mut curvature = vec![0.; size];
            for (x, y, ds) in locations {
                for (i, &(u, v, _)) in self.basis.iter().enumerate() {
                    let kx = PI * f64::from(u) / p.a;
                    let ky = PI * f64::from(v) / p.b;
                    let (sx, cx) = (kx * x).sin_cos();
                    let (sy, cy) = (ky * y).sin_cos();
                    disp[i] = norm * sx * sy;
                    curvature[i] = -((tx * kx).powi(2) + (ty * ky).powi(2)) * disp[i]
                        + 2. * tx * ty * norm * kx * ky * cx * cy;
                }
                for i in 0..size {
                    let (dm, dk) = (line_mass * ds * disp[i], ei * ds * curvature[i]);
                    for j in 0..size {
                        m[i * size + j] += dm * disp[j];
                        k[i * size + j] += dk * curvature[j];
                    }
                }
            }
        }
        if crate::settings::var_os("GRAND_FRAME_TRACE").is_some() {
            eprintln!("frame area={area} beam line mass={line_mass} EI={ei} segments={sampled:?}");
        }
    }
}
