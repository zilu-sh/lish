#[test]
fn offsets() {
    println!("create_function = {}", std::mem::offset_of!(lish::SqliteApiRoutines, create_function));
    println!("result_text = {}", std::mem::offset_of!(lish::SqliteApiRoutines, result_text));
    println!("user_data = {}", std::mem::offset_of!(lish::SqliteApiRoutines, user_data));
    println!("value_bytes = {}", std::mem::offset_of!(lish::SqliteApiRoutines, value_bytes));
    println!("value_text = {}", std::mem::offset_of!(lish::SqliteApiRoutines, value_text));
    println!("size = {}", std::mem::size_of::<lish::SqliteApiRoutines>());
}
