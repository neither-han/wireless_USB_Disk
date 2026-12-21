from pathlib import Path
import sys

base = Path(__file__).resolve().parents[1] / "web"
out = Path(sys.argv[1])


def read(name):
    return (base / name).read_text(encoding="utf8")


for page in ["ap", "sta", "settings"]:
    settings = page == "settings"
    role = "STA" if page == "sta" else "AP"
    nav = '<a href="/"' + ("" if settings else ' class="active"') + ">文件传输</a>"
    if role == "AP":
        nav += (
            '<a href="/settings"'
            + (' class="active"' if settings else "")
            + ">网络设置</a>"
        )
    part = "settings" if settings else "files"
    values = dict(
        title="网络设置" if settings else "文件传输",
        style=read("style.css"),
        navigation=nav,
        role=role,
        kicker="02 / NETWORK SETTINGS" if settings else "01 / FILE TRANSFER",
        body=read(part + ".in").replace("@actions@", read("actions.html")),
        script=read(part + ".js"),
        foot='<span id="source"></span>' if settings else "下载前请确认仪器已保存完成",
    )
    text = read("shell.in")
    for k, v in values.items():
        text = text.replace("@" + k + "@", v)
    if role == "STA":
        assert not any(
            p in text
            for p in ["/settings", "/api/network", "password", "admin", "网络设置"]
        )
    dest = out / (page + ".html")
    if not dest.exists() or dest.read_text(encoding="utf8") != text:
        dest.write_bytes(text.encode())
