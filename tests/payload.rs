#[test]
fn run_script_returns_output() {
    let out = lish::run_script("echo hello-from-lish").expect("跑出错");
    println!("输出 = {out:?}");
    assert!(out.contains("hello-from-lish"), "输出里没有那句话：{out:?}");
}
