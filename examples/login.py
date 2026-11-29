# Login flow: replace the image names with your own screenshots.
wait("username.png", 10)
click("username.png", hold_ms=40)
type("demo@example.com")
click("password.png")
type("secret")
click("login_button.png", post_click_ms=200)
wait("dashboard.png", 15)
