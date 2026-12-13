# The judge

Three suites that ask the machine nothing, run first and run in the host build too: nothing a
family reports can be believed without them.

<!-- counts: family judge -->
| Suite | Cases | On the NRO | On the Switch 2 build | On the host build | On the PS2's ELF | On the PS3's SELF |
|---|--:|--:|--:|--:|--:|--:|
| selfcheck | 16 | 16 | 16 | 16 | 16 | 16 |
| support | 271 | 244 | 237 | 270 | 39 | 252 |
| reference | 596 | 573 | 547 | 596 | 14 | 592 |
| **All** | **883** | **833** | **800** | **882** | **69** | **860** |
<!-- /counts -->

- **selfcheck**, no hardware involved. That two neighbouring floats measure one unit
  apart and a zero budget rejects them; that an absolute budget is the same on both sides of the
  expected value; that a NaN equals nothing, itself included, whatever the budget; and that three
  units in the last place reach six representable values below a power of two and three above it.
- **support**, no hardware involved: what the program does
  around a verdict rather than to reach one. First the way the run asks the services a machine may
  answer in a game's own code, by IPC or through the SDK's functions, and what answered them (see
  [The hooks mode](../Hooks.md)); then the pictures a failing case leaves and the names they
  get, one larger than the scratch among them, the detailed mode's store, screens and navigation, the start screen, the screen that asks
  whether to go on with a run, the running screen, the listening screen, the pad screen and the
  touch suite's, a tap on each of them, the foot's keys and the touch bar's boxes, the browser (its
  catalogue read from a report's lines, what a pick runs, its tabs and marks, the demos' HUD and
  pause menu, and that no mode file a script writes opens it), the start screen's line on nvn's
  window case, the mode file and its words, `all` and `hooks` among them, the
  label and the folder it names, the game family's word, the frames it runs and the levels its
  `level=` words add, the demo family's word, the machine's
  graphics memory and what `vram=` says of it, the widest mode kept
  whole in the journal, the families each frontend runs and the runner's files under its root, the `skip` result, the time a case reports (twenty cases, see [Time per
  case](../TimePerCase.md)), the journal, the crash list, the hang table, the ban list, the suites
  `skip=` leaves out and what a launch decides from them, a launch a runner stopped at its time
  limit among them, and a case its frontend says the machine could not be asked, which ends as a
  skip (thirty five cases, see [When the program ends in the middle](../Crashes.md)),
  the last copy a device waits for before it closes, and the note a late one leaves (eight cases),
  and a baseline: the limit a case's samples allow, its file and lines,
  the words that name one and the mode line they can make too long, what a run with them does and a
  made-up timed suite whose verdict pass alone it keeps (thirty eight cases, see
  [Baselines](../Baseline.md)). One case carries the whole idea: the diff picture is built from what
  the judge decided pixel by pixel, not from comparing two images, so a pixel that differs and was
  allowed to is not painted as a difference. Every line is the none tier, because none of it is a
  claim about a machine. On a computer (`make -f host.mk host-run`) the suite has all but the first,
  which asks the console's services, and these besides (`docs/cases.tsv` lists each case's builds): a backward seek that drops a buffered line, which needs the C library's own stream buffer; a
  baseline file that is there and cannot be read, which needs the computer's own file errors; a
  case that times itself, with the one that reads its line back off standard output, the debug
  channel only there, to see the time it was given last, the case counted, and a rehearsal of it
  write nothing; a run of two steps launched in processes of its own, whose first launch ends
  inside a case: the next launch skips that case as crashed and runs the rest, a new run skips it
  from the crash list, and the word `fatal` in its mode file is said once a run and changes none of
  it; the same run with that case banned on the machine its mode file names: one launch, the
  case skipped as banned with its line, then run under `unban`, and nothing changed on a machine no
  line names; the same run with `skip=` leaving its first step's suite out: one launch, each of
  its cases skipped as asked, the next step run, and a name no case came up for said; and the same
  run with a runner's `timeout` after the first launch: the case skipped as timeout with the
  runner's two numbers, off the crash list, and started again by the next run.
- **reference**, no hardware involved either: the other half
  of the judge, where the rules the cases judge by are pinned. Where clip space lands on the target,
  which pixels a triangle covers and which of two triangles owns the centres on their shared edge,
  projected from the very numbers the rasterisation cases hand the hardware, so it proves the
  geometry they draw rather than restating it. Fifteen transcendental answers as bit patterns worked
  out to fifty digits away from any C library, so a runtime that drifts moves an expected value on
  its own machine and says so there, not inside a float case. It runs in both builds, because a
  reference that answered differently on the two processors would be blamed on the graphics unit.
  Among the rest:
  - three cases on the blend table (the blend suite says why);
  - seven on the format rules: the clear and drawn pixel of all sixty formats, worked out from each
    format's name by a separate script, `tools/format-pixels.py` (it prints the table the test
    holds, and shares no code with `formatref.c`); every format's fields against its pixel; the
    half, small float and sRGB conversions inverted over every code; the quad covering exactly its
    rectangle. The format reference rounds its halves by hand: under Eden, `rint` (one `frintx`)
    rounds 1024.5 to 1025 at nearest, where the architecture gives 1024; the cpu suite checks that
    instruction;
  - twelve on intmath: 64 answers at two pixels worked out with exact rationals away from this
    program's code, each rule against a second algorithm over the whole sweep, and the wide
    multiplies against 64-bit products, with a multiply missing a high half caught by them alone;
  - one on the references' own floor and ceil (`source/roundref.h`, which their inner loops round with in place of
    the C library's): twenty one values written down from C's rules, each zero's sign, the halves either way, values
    past 2^51 in size and the infinities, and NaN kept;
  - six on fmath: 58 answers worked out with exact rationals and sixty digit decimals, the float
    judge's decisions one at a time, the answer the console never gives refused at every pixel where
    it differs, where the edge operands sit, a budget written down for every mode, and that the
    rounding cases round, ties among them, where the first sum and product are always exact;
  - twenty four on the net family's judge, `source/netref.c`: the net file, what each service is
    expected to answer from it, and every format a service answers in, each fixture written out by
    hand from the format rather than captured (the resolver's two serialisations, a certificate in
    PEM and DER and whether it is self-signed, against bytes openssl printed, a handshake's two
    certificate forms, an HTTP response head, a status document, a friend profile at the offsets the
    guest reads, a bearer token's alphabet, a result code as the platform prints one), and what nsd,
    sfdnsres, the sign-in wait, a picture url's `{size}` and a profile slot should be, what a wrong
    nsd expansion is said to be, and when a machine with its network off skips the stream cases;
  - thirteen on the cpu suite's answers, against numbers written by hand: the leading zero counts,
    the two roundings, the saturating shifts, the conversions with 64 fraction bits, the SM4
    inputs from the standard's key and constants, the rounding shifts, doubling multiplies and
    rounding narrows of the NEON gap cases, and the register shifts SSHL to UQSHL, from the Arm
    ARM's pseudocode; and CRC32 and CRC32C against the standard check values;
  - eleven on the raw 3D method words the index, instance, drawtex, query, fixed and coverage
    suites send, against words worked out by hand from deko3d's command header layout, a draw
    texture's signed source among them;
  - eight on the fixed suite's rules, `source/fixedref.c`, on a 64 by 64 target: the squares its
    four points cover and that no pixel centre sits on their edges, where a rectangle lands
    through each viewport it sets, the face a counter clockwise triangle shows under each of them
    and on a lower left device, the window depth of each z from minus one, the depth bounds with
    both ends included, and the eight alpha tests told apart by an alpha of 0.5 at three
    references, against answers worked out by hand;
  - seven on the topology suite's rules, `source/topologyref.c`: the triangles, segments and
    provoking vertices each primitive type makes of a few vertices under either convention, from
    OpenGL's table; where an index list restarts and what the vertex offset adds; the pixels the
    suite's quads, quad strip, polygon and fans cover, and that a polygon taken as a strip misses
    some; that every edge where the suite's colour changes keeps a twentieth of a pixel from
    every pixel centre; which line pixels are judged drawn, clear or neither, a quad's diagonal
    among the clear; and that a missed restart draws pixels the cases judge clear;
  - three on the copy suite's rules, `source/copyref.c`: every texel of its pictures a value of
    its own and every combination of nought and full in its conversion picture; the bytes a
    channel of nought or full becomes in BGRA8, RGB565, RGBA16F and RGBA8; and where a flipped,
    layered, scaled or padded copy puts a texel, against answers worked out by hand;
  - one on the vertex suite's rules, `source/vertexref.c`: the floats each layout gives from bytes
    worked out by hand, the components it lacks, BGRA's swap, and where a vertex, an attribute past
    the stride and a per instance element read;
  - two on the svc suite's result codes, `source/svcref.c`: six kernel results against the codes
    switchbrew's error page gives, and a line's name for a known code, success and an unknown one;
  - five on the cpu suite's floating point rules, `source/cpufpref.c`, against values worked out
    by hand from the Arm ARM's pseudocode: FRINT's roundings of a single in every mode; the estimate tables at their ends and the unsigned
    estimates; FRECPE, FRSQRTE and FRECPX of one, two, four, the edges, noughts, infinities,
    negative values and NaNs, with their flags; half precision under AHP and DN; and the order
    the minimum and maximum put NaNs and noughts in;
  - seven on the pace family's arithmetic, `source/paceref.c`: the middle, the ends, the hundredths
    and the scatter of a case's samples, a product past 64 bits divided whole, and the number and
    the sentence a line carries, against answers worked out by hand; and what the integer, the
    floating point and the vector loop and the memory walk leave, against `tools/pace-expect.py`,
    which restates them in Python and runs the floating point loop in doubles beside whole numbers;
  - sixteen on the pace-code suite's kernels, `source/pacecoderef.c`: what each leaves after one, two,
    a thousand and more iterations, a wrap of its buffer among them, against `tools/pace-code-expect.py`,
    which restates them in Python and holds its crc, aes and sha kernels to zlib's CRC-32, CRC-32C's
    check value, FIPS-197's first round and hashlib's SHA-256;
  - two on the libc family's tied sort, `source/libcref.c`: the records the case hands qsort, and
    its judge on a stable order and on one with the ties reversed, which both pass, and on a
    record torn between two, an id that is none of them, one lost to its neighbour copied twice
    and the records left as they came, each refused with its sentence;
  - nine on the clocks family, `source/clocksref.c`: a rate written whole or to four places; a 16-bit
    counter read across its wrap, and a step back; the step judge on a counter read faster and slower
    than it counts (the system tick, libnx's 52 ns clock_gettime, a counter at the processor's clock,
    microseconds), and on a counter moved 4 ms or 4 counts at a time, one that never moves and one that
    goes back; a blank's length fitted over edges with a late last one and a missed one; the rate judge
    on the system tick, a time base at 80 MHz for 79.8, 400 and 600 parts slow, no documented rate and
    a blank at 60 for 59.94; two sources over one stretch, one on another clock and one at half speed,
    and a reported rate of 19.2 MHz and of ARMv8.6's 1 GHz; a clock in milliseconds held to 500 parts and its
    step's share, against the tick and against blanks; sleeps with one try early, a frame late
    and one late try; a date a second at a time, at half speed, jumping two, going back and short;
  - four on the GBA's video suite, `source/gbavideoref.c`, against a frame, interrupts and stores worked out
    by hand from GBATEK: two frames polled as the GBA shows them, and a V-Blank flag kept through line
    227, an H-Blank flag only in the drawn lines, a skipped line, a 229th and a late V-Counter flag;
    frames of 280896 cycles within 128, and lines of 1228 cycles; one interrupt a frame on its line
    and one in each drawn line, and one a line late, one more and one lost; and the byte store rule
    in each mode, the 128 KiB repeat, a byte stored alone, a byte stored into OAM and a lost store,
    each refused with its sentence;
  - five on the PS3's spu suite, `source/spuref.c`, the SPU's instructions read from the Synergistic
    Processor Unit Instruction Set Architecture, version 1.2: every instruction's rows hashed and every
    branch's conditions, against the table `tools/spu-expect.py` works out apart, on a register as one
    128-bit number where the C loops over bytes; thirty one answers worked out by hand from the
    instructions' pages, every instruction among them; the rows judge on the instruction set's answers
    and on gbb gathering each byte's leftmost bit, as x86's PMOVMSKB does, sumb with its halves
    swapped, shlqby with its count modulo 16, rotqmbybi with its count read where rotqmby's is and
    shlqbii shifting by its whole immediate, each refused at its first row with its operands; the
    branches judge on an SPU's landings, links and conditions, and on a target not masked, a link
    register's other words left, a link four early, bihz by the whole word, biz by the whole
    register and stray bits; and the halts judge on an SPU that went past every halt and on one
    stopped by a signed compare or by an immediate not extended;
  - thirty six on the astc suite's answers: the ASTC reference decoder, `source/astcref.c`, held
    block by block to hashes of what ARM's decoder (astcenc) makes of the same twenty six blocks,
    three of them to texels worked out by hand as well, its
    weight table to values worked out by hand from the bit replication rule, one value whose
    FP16 decode lands on a byte neither other answer gives, worked out by hand, and where each astc
    and astcimage case says its expected texels come from;
  - ten on the astcimage suite's answers: the reference decoder's sRGB mode and its FP16 decode's
    byte, `AstcUnorm8Fp16`, held over the suite's whole picture to hashes of what astcenc decodes
    it to, the linear footprints both ways (to FP16 and to eight bits) and the sRGB ones once;
  - four on the eac suite's answers, against values worked out by hand from the specification's
    formula;
  - thirty two on the etc2 suite's answers: the block builders held to the bytes the suite samples,
    the ETC2 reference decoder, `source/etc2ref.c`, held block by block to hashes of what Mesa's
    decoder (26.1.6) makes of the same eighteen blocks, eleven sets of texels worked out by hand,
    and the test that names a block uploaded as it is, which every block's bytes meet and no
    block's colours do;
  - twenty six on the bcn and bcnimage suites' answers, `source/bcnref.c`: where deko3d puts each
    level and layer of a block linear array, against offsets worked out by hand from its layout
    rules, and the solid BC4 block; the bcnimage suite's picture the astcimage suite's, and its
    large textures' pictures BC1's and BC7's; every picture of `source/bcnimages.c` decoded as
    Pillow 12.3.0 decodes it (bcdec 0.985 the BC6H one), and a block of every BC7 mode and every
    BC6H mode and reserved code, unsigned and signed, as those two decode them; each interpolant
    rule's BC1 thirds and midpoints, BC3 alphas and BC4 weights against numbers worked out by hand,
    NVIDIA's the bcn suite's and BPTC's sixty-fourths what RADV read there; the byte a decoded value
    reaches a target as; and the bcnimage judge on machines made to order, every picture: the
    console's decode exact, the exact fractions rounded and cut, llvmpipe's thirds and the
    sixty-fourths bound on BC1 to BC5
    and exact on BC6H and BC7, RADV's (the sixty-fourths through a half cut toward nought) wrong
    nowhere, and a block read down its columns and a block a place aside refused;
  - fourteen on the audio family's answers: a tone's level read back from a recording, exact for a
    tone with whole periods in the run and blind to every other such tone; the frames the
    recordings are laid out in; the limiter's rule, held by hand to a steady input and to a sine,
    and mode 0's second answer, the two-step reciprocal, held to values worked out apart; the
    conversion tables' formula, held to values the renderer's own tables hold, and the level a tone
    keeps through each, held to a separate model; and the signals the listening sequence plays;
  - thirty on the video family's judge, `source/vicref.c`, held to `tools/vic-expect.py`: the
    BT.601 colours, the shift's two orders and the clamp by value, the configuration structure
    word by word and by hash, the command words, every case's output under each combination of
    its answers, and the judge on outputs made to order (see [The video family](Video.md));
  - eight on the MD5 the nvdec suite hashes its images with, `source/md5.c`: RFC 1321's test suite,
    each message whole and in pieces that straddle its blocks, and a million a's;
  - twelve on the nvdec suite's jobs and judge, `source/vp9ref.c` and `source/vp9jobs.c`: the jobs
    fit the buffer, the patches rebuild the tables `tools/vp9-jobs.py` wrote, the command words by
    hand, the block linear reading against nvtegra's own copy walk, and the verdicts on reads made
    to order (see [The nvdec suite](Nvdec.md));
  - fourteen on the pad family's rules, `source/padref.c`: the prompts, what a press is and when a
    prompt runs out, the stick distances, edges and their shape, the styles and ids, the slots and
    each controller's press, against answers worked out by hand (see [The pad family](Pad.md));
  - seven on the touch suite's rules, `source/touchref.c`, on states made to order: the prompts and
    targets, a prompt waiting out a finger already down, the first prompt's four outcomes, a tap
    within 48 pixels, two ids for two fingers, a drag's direction and id, the lift, and the note
    (see [The touch suite](Touch.md));
  - nine on the kernel family's judge, `source/schedref.c`, on traces made to order: what each
    case leaves with the scheduler's rules and without each of them, and the answers to Q1 to Q3
    (see [The kernel family](Kernel.md));
  - three on the display family's judge, `source/binderref.c`, on reply parcels built word by word:
    reden's two layouts, replies in neither, and the cases' frames and requests (see [The display
    family](Display.md));
  - seven on the blit2d suite's model and judge, `source/blit2dref.c`, held to
    `tools/blit2d-expect.py`: the source, the filled destination, every case's image under each
    combination of answers and the 2D engine's words, then the verdicts on reads made to order (see
    [The blit2d suite](Blit2d.md));
  - two on the nvn suite's scene, `source/sceneref.c`: where its quarters, the quad the depth test
    hides and the moved square are, counted pixel by pixel from the scene's description, and that
    no two of its colours and texels are alike, so a wrong pixel is named by the part it shows (see
    [The nvn family](Nvn.md));
  - two on the nvn2 suite's Mandelbrot, `source/mandelref.c`: its 896 counts against the ones unbounded
    integers give (their sum, the cells of 1 and of 16, a hash, three cells), and its picture against the bars
    painted from the furthest row to the nearest (see [The nvn2 suite](Nvn2.md));
  - nine on the game scene's arithmetic, `source/gameref.c`: the world's steps and bounces worked
    out by hand, the fill whose nearest quad is not the last drawn, where the texture, the fill and
    the cells land in a frame's image, the quarters' hash, the reads that cover the big file once in
    1024 frames, the frame times' mean, 99th percentile, longest and hitches on runs made to order,
    the audio thread's limit, the timed cases the warm-up is left out of, and the notes they end on
    (see [The game family](Game.md));
  - sixteen on the game family's levels, `source/wimsyref.c`: the model's turn in whole numbers
    against the C library's sine and cosine, the frames of a run that are judged and the path that
    ends with it, the sprite as the model seen from the front, sprites over one another, mirrored,
    doubled and cut by the target's edges, level 0's frames bit for bit, the model's transform and
    what the camera sees, and the judge on machines made to order: the one that draws level 1 as
    asked inside every range near and far, and each of those that draw it with one sample a pixel,
    no depth test, no light, a frame late, a pixel aside or not at all refused; level 2's world,
    view and textures, the machine that draws it as asked inside every range near and far, and
    those that take the nearer level of detail alone or one too coarse, draw its marks with no
    depth bias, have no depth test or keep 16 bits of depth refused; the heavy levels' crowd,
    their floors' ASTC blocks against the suite's ASTC decoder and the machine that draws them as
    asked; their hills and grass, each from its seed, the grass's five densities and its wind,
    and the machines that leave the hills or the grass out or keep the grass still refused;
    their smoke, its puffs by the frame's number, and the machines that draw none or draw it over
    what is nearer refused; their walls, the screens and plaques on them, a compute texel and a
    chain of targets worked out by hand, and the machine whose screens are a frame late
    refused; what a line says of a verdict; then the sprites' frame and a heavy one drawn and
    judged with their rows of tiles dealt out to every core the run has, from two up, each the
    frame, the verdict and the map of the pixels one thread gives, skipped on a build that names
    no cores and under `deterministic` (see [The levels](Game.md#the-levels) and
    [The cores](../Frontends.md#the-cores));
  - one on the demo family's times, `source/demoref.c`: the warm-up left out, the means,
    percentiles, longest and hitches of a run made to order, the case names carrying the frames
    asked for, the note, and the run a step gives a demo (see [The demo family](Demo.md));
  - nine on the fractal zooms' arithmetic, `source/fractalref.c`: the uniform block byte by
    byte, the zoom's path in and out and the palette's turn, every frame's step at least 16
    floats of its farthest coordinate, escapes and orbits worked out by hand in halves and
    quarters, and the palette's colours and a count's; and four that work out whole frames, on a
    computer only: each zoom's six judged frames against the hashes a machine's run is held to,
    and how many pixels of its widest and deepest frame double precision, and a machine that
    multiplies and adds apart, count otherwise (see [mandelbrot and
    julia](Demo.md#mandelbrot-and-julia));
  - seven on the fluid demo's reference and judge, `source/demo_fluidref.c`: the script's jets and
    bursts against values worked out by hand, each pass on fields made to order, the bits a 16 by 9
    run of 64 frames leaves, pinned so a processor or compiler that rounds otherwise says so here
    and not in the demo, the frames a run judges on each level, the aliasing level's shifts and
    words and a frame's fields handed to the next, the comparison's budgets and a NaN's, the judge
    on eleven machines made to order, each wrong in one way, failing the checks that way reaches
    and no other (see [The fluid demo](Fluid.md));
    and no other, and the notes (see [The fluid demo](Fluid.md));
  - eight on the demos' music, `source/music.c`, `source/musiccompose.c` and
    `source/musicscore.txt`, with no sample of a track rendered: the FM synthesizer's log-sine and
    exponential tables against the sine and attenuations worked out by hand, the chip's eight
    waveforms at the points that tell them apart, a note's phase step (A4 at 440 Hz by hand, every
    note within a cent of equal temperament), the envelope's attack and decay at the chip's
    sixteen rates as it plays, every voice's patch and the surround's 4.7 cents; then what the
    composer writes: for 32 seeds of each track every note in the key, the pads on the bar's
    chord, the lead in its range and on the chord at the first and third beats; 64 seeds 64
    different first passes, a seed twice the same, the intro only on the first pass; and each
    channel its part, the kit on one channel, the echo the lead's notes late and softer, the
    double and the harmony only where the form asks (see [The music family](Music.md));
  - eleven on the tex8k suite's judge, `source/tex8kref.c`: the graphics memory its textures want
    of a machine and what it says of one with less, its BC7 mode 6 and BC1 blocks against the
    bytes and texels Pillow 12.3.0 decodes them to, both ways a BC1 code may become eight bits, its
    RGBA8 texels, their fast fill and a salt past 63 folded, its ASTC texels against the picture's
    from the block their tile shifts in, BC7's bound in each region against the texel it was
    measured at, where its regions, levels, samples, copy-out and the processor's square sit, the
    blocks its raw copies cover across levels 3 and 4 and in the mip tail, and its percentile and
    distance (see [the graphics family](Graphics.md#tex8k));
  - twelve on the coverage suite's answers, `source/coverageref.c`: deko3d's standard sample
    positions read back to sixteenths, the mask a rectangle to a pixel's centre or a quarter into
    it covers at two, four and eight samples and with every sample at the centre, the suite's own
    two patterns and its 2 by 2 grid, each split at least a sixteenth from its edge, the modulation
    table entries a quarter to all read, and every modulated channel a whole byte under a factor
    kept to eight bits (see [the graphics family](Graphics.md#coverage));
  - five on the stencil suite's rules, `source/stencilref.c`: the eight compares against the three
    bands in eight different ways, every op at the two values the op cases hold, the ends of the
    range, and the two masks (see [the graphics family](Graphics.md#stencil));
  - six on the lod suite's rules, `source/lodref.c`: whole lambdas from its gradients, one along y
    scaled by the width landing a level up, nearest mip filtering's edges, its coordinate's margin
    on every level, an offset counted in a level's own texels against one in level nought's, and
    its blended value exact in a float (see [the graphics family](Graphics.md#lod)).
