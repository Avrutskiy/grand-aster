//! Offline experiment on the accepted 146 body. Each wire samples the same
//! board at its own position. The two polarizations retain 146's passive
//! frequency-dependent participation. Frame, yield and pin compliance remain
//! common to the course in this experiment.
use crate::{complex::C64, params::PolarizationLaw, soundboard::Soundboard, unison::{self, Cluster, MAX_OSC}};

pub struct WireMobility<'a> {
    board: &'a Soundboard,
    // Outer products at the wire contacts, relative to the course centre.
    products: Vec<[f64; 6]>,
}

impl<'a> WireMobility<'a> {
    pub fn new(board: &'a Soundboard, note: u8, count: usize, spacing: f64, center: &[f64]) -> Self {
        assert_eq!(board.params.bridge_mass, 0.0, "this experiment assumes the 146 bridge mass law");
        let shapes: Vec<_> = (0..count).map(|j|
            board.offset_shapes(note, board.wire_offset(note, j, count, spacing))).collect();
        let products = center.iter().enumerate().map(|(m, &c)| {
            let mut row = [0.0; 6];
            for i in 0..count {
                for j in 0..=i {
                    row[i*(i+1)/2+j] = shapes[i][m] * shapes[j][m] - c*c;
                }
            }
            row
        }).collect();
        Self { board, products }
    }

    pub fn cluster(&self, dv: &[C64], dh: &[C64], eps: C64, reference: C64, pol: PolarizationLaw, hz: f64, scale: f64, frame_delta:[C64;6]) -> Cluster {
        let w = std::f64::consts::TAU * hz;
        let mut delta = frame_delta;
        let count = dv.len();
        for (md,row) in self.board.modes.iter().zip(&self.products) {
            let pole = C64::new(0.0,w*scale) /
                C64::new(md.omega*md.omega-w*w, 2.0*self.board.sigma(md)*w);
            for k in 0..count*(count+1)/2 { delta[k] += pole.scale(row[k]); }
        }
        let n = count + dh.len();
        let mut a = [[C64::ZERO; MAX_OSC]; MAX_OSC];
        let (h,x) = pol.sideways(eps, reference, hz);
        // For this preset smooth=0, so both coupling blocks are proportional
        // to the same reciprocal board mobility matrix.
        assert_eq!(pol.smooth, 0.0);
        let (hs,xs) = pol.sideways(C64::ONE, C64::ONE, hz);
        for i in 0..n {
            for j in 0..n {
                let (p,q) = (i%count,j%count);
                let d = delta[p.max(q)*(p.max(q)+1)/2+p.min(q)];
                a[i][j] = -match (i<count,j<count) {
                    (true,true) => eps+d,
                    (false,false) => h+d*hs,
                    _ => x+d*xs,
                };
            }
            a[i][i] += if i<count {dv[i]} else {dh[i-count]};
        }
        let result=unison::eigen_symmetric(&a,n);
        assert!(result.lam[..n].iter().all(|l| l.re < 0.0 && l.im.is_finite()), "unstable wire cluster at {hz} Hz");
        if crate::settings::var_os("WIRE_CHECK_MODES").is_some() {
            let mut orth = 0.0_f64;
            let mut residual = 0.0_f64;
            for k in 0..n {
                for j in 0..n {
                    let mut dot=C64::ZERO;
                    let mut av=C64::ZERO;
                    for i in 0..n {
                        dot+=result.v[i][k]*result.v[i][j];
                        av+=a[j][i]*result.v[i][k];
                    }
                    orth=orth.max((dot-if k==j {C64::ONE} else {C64::ZERO}).norm());
                    residual=residual.max((av-result.v[j][k]*result.lam[k]).norm());
                }
            }
            if orth>1e-5 || residual>1e-5 {eprintln!("ill conditioned wire cluster {hz} Hz, VtV {orth}, residual {residual}");}
        }
        result
    }
}
