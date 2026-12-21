// Placeholder entry point; the app agent replaces this.
import ZXMachine
let m = zx_machine_create(nil)
zx_machine_run_frame(m)
print("ZXSim stub, frame \(zx_machine_frame_count(m))")
zx_machine_free(m)
