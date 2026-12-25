# Zippe la bibliothèque standard de Python pour le Python minimal du paquet
# (sans tests, Tk, IDLE, site-packages…). Usage : pyzip.py <Lib> <sortie.zip>
import os
import sys
import zipfile

src, out = sys.argv[1], sys.argv[2]
SKIP = {"test", "tests", "tkinter", "idlelib", "site-packages", "ensurepip", "lib2to3", "distutils", "turtledemo",
        "pydoc_data", "venv", "msilib", "curses", "sqlite3", "__pycache__", "unittest", "dbm", "xmlrpc", "wsgiref"}
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for dirpath, dirnames, filenames in os.walk(src):
        dirnames[:] = [d for d in dirnames if d not in SKIP]
        for f in filenames:
            if f.endswith(".py"):
                full = os.path.join(dirpath, f)
                z.write(full, os.path.relpath(full, src))
