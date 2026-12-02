//! Listening experiment: three nested smooth strips per wire. Their positive
//! potential energies sum to the original felt potential on a rigid target.
use super::{
    CL, ContactSolver, MAX_CONTACT_S, NS, NoteParams, RELEASE_AFTER_S, RESIDUAL_TERMS, partial_gain,
};
use std::f64::consts::{PI, TAU};

const B: usize = 3;
const N: usize = NS * B;
const WIDTH: [f64; B] = [0.12, 0.65, 1.0]; // full lengths relative to the stock strip
const DEPTH: [f64; B] = [0.0, 0.000020, 0.000120]; // experimental recruitment depths in metres
type Ports = [f64; N];
type Matrix = [[f64; N]; N];

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Footprint {
    Flat,
    Smooth,
    Growing,
    Control,
}
impl Footprint {
    pub(super) fn selected() -> Self {
        match crate::settings::var("GRAND_CONTACT_PATCH").as_deref() {
            Ok("smooth") => Self::Smooth,
            Ok("growing") => Self::Growing,
            Ok("control") => Self::Control,
            Ok("flat") | Err(_) => Self::Flat,
            other => panic!("invalid footprint {other:?}"),
        }
    }
    pub(super) fn growing(self) -> bool {
        matches!(self, Self::Growing | Self::Control)
    }
    pub(super) fn weight(self, z: f64) -> f64 {
        let sinc = if z.abs() < 1e-9 { 1.0 } else { z.sin() / z };
        if self == Self::Flat {
            return sinc;
        }
        // Fourier coefficient of (1+cos(2πx/W))/W on [-W/2,W/2].
        if (z.abs() - PI).abs() < 1e-7 {
            0.5
        } else {
            sinc / (1.0 - (z / PI).powi(2))
        }
    }
    fn weights(self, z: f64) -> [f64; B] {
        std::array::from_fn(|j| self.weight(z * if self == Self::Control { 1.0 } else { WIDTH[j] }))
    }
}
#[derive(Default)]
pub(super) struct GrowingPatch {
    modes: Vec<(usize, [f64; B], f64)>,
    mobility: Matrix,
    tail: Matrix,
    bridge: [f64; B],
    agraffe: [f64; B],
    previous: Ports,
    force: Ports,
    psi: Ports,
}
impl GrowingPatch {
    pub(super) fn stored_energy(&self) -> f64 {
        let residual = |force: &Ports| {
            self.tail
                .iter()
                .zip(force)
                .map(|(row, f)| f * row.iter().zip(force).map(|(c, g)| c * g).sum::<f64>())
                .sum::<f64>()
        };
        self.psi.iter().map(|p| p * p).sum::<f64>()
            + (residual(&self.force) + residual(&self.previous)) / 2.0
    }

    pub(super) fn clear(&mut self) {
        self.modes.clear();
        self.mobility = [[0.; N]; N];
        self.tail = [[0.; N]; N];
        self.bridge = [0.; B];
        self.agraffe = [0.; B];
        self.previous = [0.; N];
        self.force = [0.; N];
        self.psi = [0.; N];
    }
    pub(super) fn add_mode(
        &mut self,
        s: usize,
        point: f64,
        z: f64,
        gamma: f64,
        profile: Footprint,
    ) {
        let phi = profile.weights(z).map(|w| w * point);
        self.modes.push((s, phi, gamma));
        for a in 0..B {
            for b in 0..B {
                self.mobility[s * B + a][s * B + b] += gamma * phi[a] * phi[b];
            }
        }
    }
}
// Unilateral energy-quadratised contact, same time step as the original solver.
// H = I + sqrt(a) M sqrt(a) is positive definite even for coincident ports.
fn contact_forces(a: Ports, b: Ports, m: &Matrix, mu: f64) -> Ports {
    let mut active = a.map(|x| x > 0.);
    let root = a.map(f64::sqrt);
    loop {
        let mut l = [[0.; N]; N];
        let mut rhs = [0.; N];
        for i in 0..N {
            if !active[i] {
                continue;
            }
            rhs[i] = b[i] / root[i];
            for j in 0..=i {
                if !active[j] {
                    continue;
                }
                let mut v = if i == j { 1. } else { 0. };
                v += root[i] * (m[i][j] + mu) * root[j];
                for k in 0..j {
                    v -= l[i][k] * l[j][k];
                }
                if i == j {
                    l[i][j] = v.sqrt();
                } else {
                    l[i][j] = v / l[j][j];
                    rhs[i] -= l[i][j] * rhs[j];
                }
            }
            rhs[i] /= l[i][i];
        }
        let mut solved = [0.; N];
        let mut again = false;
        for i in (0..N).rev() {
            if !active[i] {
                continue;
            }
            let mut r = rhs[i];
            for j in i + 1..N {
                r -= l[j][i] * solved[j];
            }
            solved[i] = r / l[i][i];
        }
        let forces = std::array::from_fn(|i| solved[i] * root[i]);
        for i in 0..N {
            if active[i] && forces[i] < 0. {
                active[i] = false;
                again = true;
            }
        }
        if !again {
            return forces;
        }
    }
}

impl ContactSolver {
    pub(super) fn begin_growing(
        &mut self,
        note: &NoteParams,
        upper: &[f64; 3],
        kmax: u32,
        half: f64,
        mass: f64,
        sq: [f64; NS],
        velocity: f64,
    ) {
        let p = &mut self.patch;
        let mut tail = [[0.; B]; B];
        for k in kmax + 1..=kmax + RESIDUAL_TERMS {
            let n = f64::from(k);
            let point = (n * PI * (1. - note.strike_pos)).sin() * partial_gain(note, upper, k);
            let phi = self.footprint.weights(n * half).map(|x| x * point);
            let w = TAU * crate::params::partial_freq(note.f0, note.b, k);
            let compliance = 1. / (mass * w * w);
            for j in 0..B {
                let v = phi[j] * compliance * note.tension * n * PI / note.length;
                p.bridge[j] += v;
                p.agraffe[j] += if k % 2 == 0 { -v } else { v };
                for h in 0..B {
                    tail[j][h] += phi[j] * phi[h] * compliance;
                }
            }
        }
        for s in 0..NS {
            if self.sigma[s] == 0. {
                continue;
            }
            for j in 0..B {
                for h in 0..B {
                    let t = tail[j][h] * sq[s] / self.sigma[s].powi(2);
                    p.tail[s * B + j][s * B + h] = t;
                    p.mobility[s * B + j][s * B + h] += t;
                }
            }
        }
        let mut w = [0.; N];
        for (i, (s, phi, _)) in p.modes.iter().enumerate() {
            for j in 0..B {
                w[s * B + j] += phi[j] * self.lanes[i / CL].q0[i % CL];
            }
        }
        let mut x = f64::INFINITY;
        for s in 0..NS {
            if self.sigma[s] == 0. {
                continue;
            }
            for j in 0..B {
                if self.footprint == Footprint::Control && j > 0 {
                    continue;
                }
                x = x.min(self.offset[s] + w[s * B + j] + DEPTH[j]);
            }
        }
        if x.is_finite() {
            self.x0 = x;
            self.x1 = x - velocity * self.dt;
            self.y0 = self.x0;
            self.y1 = self.x1;
        }
    }
    fn layer(&self, u: f64, j: usize) -> (f64, f64, f64) {
        if self.footprint == Footprint::Control {
            return if j == 0 && u > 0. {
                self.felt(u)
            } else {
                (0., 0., 0.)
            };
        }
        let at = |depth: f64| {
            if u > depth {
                self.felt(u - depth)
            } else {
                (0., 0., 0.)
            }
        };
        let (v, f, k) = at(DEPTH[j]);
        if j + 1 == B {
            return (v, f, k);
        }
        let (v1, f1, k1) = at(DEPTH[j + 1]);
        (v - v1, f - f1, k - k1)
    }
    pub(super) fn growing_step(&mut self, shank_force: f64, x_star: f64, mu: f64) -> (f64, f64) {
        let dt = self.dt;
        let (mut current, mut previous, mut predicted) = ([0.; N], [0.; N], [0.; N]);
        for (i, (s, phi, _)) in self.patch.modes.iter().enumerate() {
            let (ln, l) = (&self.lanes[i / CL], i % CL);
            for j in 0..B {
                let a = s * B + j;
                current[a] += phi[j] * ln.q0[l];
                previous[a] += phi[j] * ln.q1[l];
                predicted[a] += phi[j] * ln.pred[l];
            }
        }
        let mut g = [0.; N];
        let mut a = [0.; N];
        let mut b = [0.; N];
        let mut old_u = [0.; N];
        let mut free_u = [0.; N];
        for i in 0..N {
            let s = i / B;
            let share = self.sigma[s];
            if share == 0. {
                continue;
            }
            let d = self.offset[s];
            let correction = |force: &Ports| {
                (0..B)
                    .map(|j| self.patch.tail[i][s * B + j] * force[s * B + j])
                    .sum::<f64>()
            };
            let u = self.x0 - d - current[i] - correction(&self.patch.force);
            old_u[i] = self.x1 - d - previous[i] - correction(&self.patch.previous);
            free_u[i] = x_star - d - predicted[i];
            let (v, f, k) = self.layer(u, i % B);
            if v <= 0. {
                continue;
            }
            g[i] = share.sqrt() * f / (2. * v).sqrt();
            a[i] = g[i] * g[i] / 4. + share * self.alpha * k / (2. * dt);
            b[i] = g[i] * self.patch.psi[i] + a[i] * (free_u[i] - old_u[i]);
        }
        let f = contact_forces(a, b, &self.patch.mobility, mu);
        let wire: [f64; NS] = std::array::from_fn(|s| f[s * B..(s + 1) * B].iter().sum());
        let total: f64 = wire.iter().sum();
        for i in 0..N {
            if self.sigma[i / B] == 0. {
                continue;
            }
            let next = free_u[i]
                - mu * total
                - self.patch.mobility[i]
                    .iter()
                    .zip(f)
                    .map(|(z, w)| z * w)
                    .sum::<f64>();
            self.max_u = self.max_u.max(next);
            if next <= DEPTH[i % B] {
                self.patch.psi[i] = 0.;
            } else if f[i] > 0. {
                self.patch.psi[i] += g[i] * (next - old_u[i]) / 2.;
            }
        }
        let mut bridge = 0.;
        let mut agraffe = 0.;
        for (i, (s, phi, gamma)) in self.patch.modes.iter().enumerate() {
            let (ln, l) = (&mut self.lanes[i / CL], i % CL);
            let q = ln.pred[l] + gamma * (0..B).map(|j| phi[j] * f[s * B + j]).sum::<f64>();
            ln.pred[l] = 2. * ln.c[l] * q - ln.e[l] * ln.q0[l];
            ln.q1[l] = ln.q0[l];
            ln.q0[l] = q;
            bridge += ln.out_w[l] * q;
            agraffe += ln.out_a[l] * q;
        }
        for i in 0..N {
            if self.capture_wire.is_none_or(|s| s == i / B) {
                bridge += self.patch.bridge[i % B] * f[i];
            }
            agraffe += self.patch.agraffe[i % B] * f[i];
        }
        if self.shank_mass > 0.0 {
            let next = 2. * self.y0 - self.y1 - dt * dt / self.shank_mass * shank_force;
            self.y1 = self.y0;
            self.y0 = next;
        }
        self.x1 = self.x0;
        self.x0 = x_star - mu * total;
        self.f1 = self.f0;
        self.f0 = wire;
        self.patch.previous = self.patch.force;
        self.patch.force = f;
        self.samples += 1;
        self.max_force = self.max_force.max(total);
        if total > 0. {
            self.contact_samples += 1;
            self.separated = 0;
        } else if self.contact_samples > 0 || self.samples > 1 {
            self.separated += 1;
        }
        if self.separated as f64 * dt > RELEASE_AFTER_S || self.samples as f64 * dt > MAX_CONTACT_S
        {
            self.active = false;
        }
        (bridge, agraffe)
    }
}
