/-
Circles inside circles in Lean 4, a flat fractal for the relief on a mesh.

With Fractalize a mesh, a formula is asked in the plane z = 0, and its lines become the relief.
Every step folds the plane into one square and turns it inside out at a circle. Power sets how
strongly: try 2 to 3. The trap can be used as the height too (Height follows: The color pattern).

input: float line_width = 0.004 [0, 0.05] How wide the lines are.
suggested: power=2.4, iterations=9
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

structure Orbit where
  step : Float        -- when the point escaped; -1 = never
  radius : Float
  derivative : Float
  trap : Float

/-- Euler's number. -/
def euler : Float := 2.718281828459045

/-- For formulas that know how far a point is from their lines. 0 or less is inside. -/
@[inline] def fromDistance (s : Settings) (distance trap : Float) : Orbit :=
  let radius := s.bailout * euler  -- just far enough out that the app works out this distance again
  ⟨if distance <= 0 then -1 else 0, radius, radius / 2 / (if distance > 1e-12 then distance else 1e-12), trap⟩

@[inline] def least (a b : Float) : Float := if a < b then a else b
@[inline] def most (a b : Float) : Float := if a > b then a else b

/-- Moves a coordinate by even numbers until it lies between -1 and 1. -/
@[inline] def fold (a : Float) : Float := a - 2 * Float.floor (a / 2 + 0.5)

/-- One step of the formula for a place `x`, `y`, and how much larger it has become (`size`).
`near` is the smallest squared distance to the middle so far. -/
def follow (s : Settings) : Nat → Float → Float → Float → Float → Orbit
  | 0, x, y, size, near =>
    fromDistance s (least x.abs y.abs / size / 2 - s.input "line_width") (least near.sqrt 1)
  | left + 1, x, y, size, near =>
    let x := fold x
    let y := fold y
    let r2 := most (x * x + y * y) 1e-9
    let k := s.power / 2 / r2
    follow s left (x * k) (y * k) (size * k) (least near r2)

/-- Without a mesh it is a plate. -/
def iterate (s : Settings) (x y z : Float) : Orbit :=
  let plate := 0.1 + s.input "line_width"
  if z.abs > plate then fromDistance s (z.abs - plate) 1 else follow s s.maxSteps x y 1 huge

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
    let reply := "ok=1\nname=Circles in circles (flat, Lean)\ndegree=2\n".toUTF8
    output.write (putU32 ByteArray.empty reply.size ++ reply)
    output.flush
    serve input output (parse (String.fromUTF8! text))
  else if head.get! 0 == 'E'.toUInt8 then
    let data ← readExact input (24 * n)
    let mut orbits : Array Orbit := Array.mkEmpty n
    for i in [0:n] do
      orbits := orbits.push (iterate s (getFloat data (8 * i)) (getFloat data (8 * (n + i))) (getFloat data (8 * (2 * n + i))))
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
