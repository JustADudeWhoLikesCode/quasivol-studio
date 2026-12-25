/-
The Mandelbulb and its Julia sets in Lean 4. Gives the same volume as the built-in C++.

QuasiVol Studio compiles this file with your Lean toolchain the first time it is used.
To make your own formula, copy the file, change `next`, and choose the copy under
Source > File on the Fractal page. A line such as `input: float scale = 2 [1, 3] What it does`
in a comment gives it a setting in the app, which `s.input "scale"` reads. See docs/KERNELS.md.
-/

/-- Larger than any distance. Numbers like this one need a name of their own: written inside
the formula, Lean works them out again at every step, which is hundreds of times slower. -/
def huge : Float := 1e300

structure Settings where
  power : Float := 8
  maxSteps : Nat := 12
  bailout : Float := 2
  thetaPhase : Float := 0
  phiPhase : Float := 0
  juliaMix : Float := 0
  juliaX : Float := 0
  juliaY : Float := 0
  juliaZ : Float := 0
  standard : Bool := true
  trap : String := "origin"
  trapRadius : Float := 0.5
  inputs : List (String × Float) := []  -- what the file declares with "input:"

/-- An input by its name, such as `s.input "scale"`. 0 if it isn't declared. -/
def Settings.input (s : Settings) (name : String) : Float := (s.inputs.lookup name).getD 0

structure Point where
  x : Float
  y : Float
  z : Float

def Point.norm (p : Point) : Float := Float.sqrt (p.x * p.x + p.y * p.y + p.z * p.z)

structure Orbit where
  step : Float        -- when the point escaped; -1 = never
  radius : Float
  derivative : Float
  trap : Float

/-- One step of the formula, `z ↦ z^power + c`, and the derivative with it. -/
@[inline] def next (s : Settings) (c : Point) (p : Point) (r dr : Float) : Point × Float :=
  let rho := Float.sqrt (p.x * p.x + p.y * p.y)
  let theta := s.power * (if s.standard then Float.atan2 rho p.z else Float.atan2 p.z rho) + s.thetaPhase
  let phi := s.power * Float.atan2 p.y p.x + s.phiPhase
  let size := Float.pow r s.power
  let flat := size * (if s.standard then Float.sin theta else Float.cos theta)
  let up := size * (if s.standard then Float.cos theta else Float.sin theta)
  let grown := s.power * Float.pow r (s.power - 1) * dr + (1 - s.juliaMix)
  (⟨flat * Float.cos phi + c.x, flat * Float.sin phi + c.y, up + c.z⟩, if grown < huge then grown else huge)

@[inline] def trapValue (s : Settings) (p : Point) (r : Float) : Float :=
  match s.trap with
  | "x" => p.x.abs
  | "y" => p.y.abs
  | "z" => p.z.abs
  | "sphere" => (r - s.trapRadius).abs
  | _ => r

/-- Follows a point for at most `left` more steps. Lean can see that this always ends. -/
def follow (s : Settings) (c : Point) : Nat → Nat → Point → Float → Float → Orbit
  | left, i, p, dr, near =>
    let r := p.norm
    let t := trapValue s p r
    let near := if t < near then t else near
    if r > s.bailout then ⟨i.toFloat, r, dr, near⟩
    else match left with
      | 0 => ⟨-1, r, dr, near⟩
      | left + 1 =>
        let (q, grown) := next s c p r dr
        follow s c left (i + 1) q grown near

def iterate (s : Settings) (p : Point) : Orbit :=
  let m := s.juliaMix
  let c : Point := ⟨(1 - m) * p.x + m * s.juliaX, (1 - m) * p.y + m * s.juliaY, (1 - m) * p.z + m * s.juliaZ⟩
  follow s c s.maxSteps 0 p 1 huge

/-! The rest talks to QuasiVol Studio. -/

partial def readExact (h : IO.FS.Stream) (n : Nat) (got : ByteArray := ByteArray.empty) : IO ByteArray := do
  if got.size >= n then return got
  let more ← h.read (USize.ofNat (n - got.size))
  if more.isEmpty then throw (IO.userError "closed")
  readExact h n (if got.isEmpty then more else got ++ more)

def getU32 (b : ByteArray) (i : Nat) : Nat :=
  (b.get! i).toNat + 256 * ((b.get! (i + 1)).toNat + 256 * ((b.get! (i + 2)).toNat + 256 * (b.get! (i + 3)).toNat))

def putU32 (b : ByteArray) (n : Nat) : ByteArray :=
  (((b.push n.toUInt8).push (n / 256).toUInt8).push (n / 65536).toUInt8).push (n / 16777216).toUInt8

@[inline] def getFloat (b : ByteArray) (i : Nat) : Float :=
  let at' (k : Nat) : UInt64 := (b.get! (i + k)).toUInt64
  Float.ofBits (at' 0 ||| (at' 1 <<< 8) ||| (at' 2 <<< 16) ||| (at' 3 <<< 24)
    ||| (at' 4 <<< 32) ||| (at' 5 <<< 40) ||| (at' 6 <<< 48) ||| (at' 7 <<< 56))

@[inline] def putFloat (b : ByteArray) (x : Float) : ByteArray :=
  let v := x.toBits
  let b := (((b.push v.toUInt8).push (v >>> 8).toUInt8).push (v >>> 16).toUInt8).push (v >>> 24).toUInt8
  (((b.push (v >>> 32).toUInt8).push (v >>> 40).toUInt8).push (v >>> 48).toUInt8).push (v >>> 56).toUInt8

def digits (s : String) : Nat :=
  s.foldl (fun n c => if c.isDigit then 10 * n + (c.toNat - '0'.toNat) else n) 0

/-- Reads numbers such as -0.4, 12 and 1.5e-07. -/
def toNumber (text : String) : Float :=
  let text := text.toLower
  let (body, exponent) := match text.splitOn "e" with
    | [a, b] => (a, if b.startsWith "-" then -(digits b : Int) else (digits b : Int))
    | _ => (text, 0)
  let (whole, part) := match body.splitOn "." with
    | [a, b] => (a, b)
    | _ => (body, "")
  let size := (digits (whole ++ part)).toFloat * Float.pow 10 (Float.ofInt (exponent - part.length))
  if body.startsWith "-" then -size else size

def parse (text : String) : Settings :=
  (text.splitOn "\n").foldl (init := {}) fun s line =>
    match line.splitOn "=" with
    | [key, value] =>
      match key with
      | "power" => { s with power := toNumber value }
      | "max_steps" => { s with maxSteps := digits value }
      | "bailout" => { s with bailout := toNumber value }
      | "theta_phase" => { s with thetaPhase := toNumber value }
      | "phi_phase" => { s with phiPhase := toNumber value }
      | "julia_mix" => { s with juliaMix := toNumber value }
      | "julia_x" => { s with juliaX := toNumber value }
      | "julia_y" => { s with juliaY := toNumber value }
      | "julia_z" => { s with juliaZ := toNumber value }
      | "formula" => { s with standard := value == "standard" }
      | "trap" => { s with trap := value }
      | "trap_radius" => { s with trapRadius := toNumber value }
      | _ => { s with inputs := (key, toNumber value) :: s.inputs }
    | _ => s

partial def serve (input output : IO.FS.Stream) (s : Settings) : IO Unit := do
  let head ← readExact input 5
  let n := getU32 head 1
  if head.get! 0 == 'S'.toUInt8 then
    let text ← readExact input n
    let reply := "ok=1\nname=Mandelbulb (Lean)\n".toUTF8
    output.write (putU32 ByteArray.empty reply.size ++ reply)
    output.flush
    serve input output (parse (String.fromUTF8! text))
  else if head.get! 0 == 'E'.toUInt8 then
    let data ← readExact input (24 * n)
    let mut orbits : Array Orbit := Array.mkEmpty n
    for i in [0:n] do
      orbits := orbits.push (iterate s ⟨getFloat data (8 * i), getFloat data (8 * (n + i)), getFloat data (8 * (2 * n + i))⟩)
    let mut out := ByteArray.emptyWithCapacity (32 * n)
    for o in orbits do out := putFloat out o.step
    for o in orbits do out := putFloat out o.radius
    for o in orbits do out := putFloat out o.derivative
    for o in orbits do out := putFloat out o.trap
    output.write out
    output.flush
    serve input output s

def main : IO Unit := do
  try serve (← IO.getStdin) (← IO.getStdout) {}
  catch _ => pure ()
