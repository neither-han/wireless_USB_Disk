from pathlib import Path
import sys

base = Path(__file__).resolve().parents[1] / "web"


def read(file):
    return (base / file).read_text(encoding="utf8")


html = read("shell.in")
for key, value in dict(
    title="文件下载",
    style=read("style.css"),
    navigation='<a class="active" href="/">下载</a><a id="navUpload" hidden href="/upload.html">上传</a>',
    role="STA",
    kicker="01 / FILE DOWNLOAD",
    body=read("files.in").replace("@actions@", read("actions.html")),
    script=read("files.js"),
    foot="下载前请确认仪器已保存完成",
).items():
    html = html.replace("@" + key + "@", value)
assert all(
    x not in html
    for x in ["/settings", "/api/network", "password", "管理密钥", "网络设置"]
)
dest = Path(sys.argv[1]) / "sta.html"
if not dest.exists() or dest.read_bytes() != html.encode():
    dest.write_bytes(html.encode())
