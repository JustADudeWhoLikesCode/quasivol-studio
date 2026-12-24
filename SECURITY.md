# Security

## Report a problem

Please **don't open a public issue**. Use a [private report](https://github.com/JustADudeWhoLikesCode/quasivol-studio/security/advisories/new)
(*Security > Report a vulnerability*). Say what an attacker could do and how to see it; a small file that shows it is ideal.
This is a hobby project: expect an answer within about two weeks. Only the newest version gets fixes.

## What the program promises

* **Opening a file runs nothing.** Projects, volumes, meshes, pictures and settings from strangers may be damaged or malicious.
  At worst they are refused with a message.
* **Formulas ask first.** A project can bring a formula of its own, which is a program. It runs only after you agreed, and
  again you are asked when it has changed. A project can't choose which program runs it.
* **Only this computer.** The program listens on `127.0.0.1`, answers only with the key of the current start, and never
  contacts another computer.

If you can break one of these, that is a security problem, and so is any file that makes the program write outside the
places you chose, or crash.

## What it doesn't promise

* A formula that you allowed runs with your permissions, like any program. Read it before, or don't allow it.
* `.blend`, FBX, Alembic and USD files are read by your copy of Blender, with scripts inside the file switched off. Problems of
  Blender itself belong to [Blender](https://developer.blender.org).
* Large settings can need more memory or time than a computer has.
