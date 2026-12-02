use std::sync::OnceLock;
pub fn path()-> &'static [(f64,f64)] {
    static DATA:OnceLock<Vec<(f64,f64)>>=OnceLock::new();
    DATA.get_or_init(||include_str!("../../../../model/case_path.txt").lines().map(|line|{
        let (x,y)=line.split_once(' ').unwrap();(x.parse().unwrap(),y.parse().unwrap())
    }).collect())
}
pub fn inside(x:f64,y:f64)->bool {
    let v=path();let mut inside=false;
    for (a,b) in v.iter().zip(v.iter().cycle().skip(1)) {
        if (a.1>y)!=(b.1>y) && x<(b.0-a.0)*(y-a.1)/(b.1-a.1)+a.0 {inside=!inside;}
    }
    inside
}
