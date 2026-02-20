import json
import queue
import threading
import time
import tkinter as tk
from tkinter import messagebox, ttk

import serial
from serial.tools import list_ports


class JC02InterfaceApp:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.root.title("JC02 Firmware Interface")
        self.root.geometry("760x520")

        self.serial_port = None
        self.reader_thread = None
        self.stop_event = threading.Event()
        self.incoming = queue.Queue()

        self.last_measurement = tk.StringVar(value="--.- m")
        self.measurement_age = tk.StringVar(value="Age: --")
        self.connection_state = tk.StringVar(value="Disconnected")
        self.status_text = tk.StringVar(value="Ready")
        self.last_measurement_timestamp = None

        self._build_ui()
        self._refresh_ports()
        self._poll_incoming()
        self._update_measurement_age()
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _build_ui(self):
        main = ttk.Frame(self.root, padding=12)
        main.pack(fill=tk.BOTH, expand=True)

        conn_frame = ttk.LabelFrame(main, text="Connection", padding=10)
        conn_frame.pack(fill=tk.X)

        ttk.Label(conn_frame, text="COM Port:").grid(row=0, column=0, sticky="w")
        self.port_combo = ttk.Combobox(conn_frame, width=20, state="readonly")
        self.port_combo.grid(row=0, column=1, padx=8, sticky="w")

        ttk.Label(conn_frame, text="USB Baud: 115200").grid(row=0, column=2, sticky="w")

        ttk.Button(conn_frame, text="Refresh Ports", command=self._refresh_ports).grid(
            row=0, column=3, padx=8
        )
        self.connect_button = ttk.Button(conn_frame, text="Connect", command=self._connect)
        self.connect_button.grid(row=0, column=4, padx=4)
        self.disconnect_button = ttk.Button(
            conn_frame, text="Disconnect", command=self._disconnect, state=tk.DISABLED
        )
        self.disconnect_button.grid(row=0, column=5, padx=4)

        ttk.Label(conn_frame, text="State:").grid(row=1, column=0, sticky="w", pady=(10, 0))
        ttk.Label(conn_frame, textvariable=self.connection_state).grid(
            row=1, column=1, columnspan=3, sticky="w", pady=(10, 0)
        )

        measure_frame = ttk.LabelFrame(main, text="Measurement", padding=10)
        measure_frame.pack(fill=tk.X, pady=(12, 0))

        ttk.Label(measure_frame, text="Last Distance:", font=("Segoe UI", 12)).grid(
            row=0, column=0, sticky="w"
        )
        ttk.Label(
            measure_frame,
            textvariable=self.last_measurement,
            font=("Segoe UI", 22, "bold"),
        ).grid(row=0, column=1, padx=12, sticky="w")
        ttk.Label(
            measure_frame,
            textvariable=self.measurement_age,
            font=("Segoe UI", 11),
        ).grid(row=0, column=2, padx=12, sticky="w")

        controls_frame = ttk.LabelFrame(main, text="Controls", padding=10)
        controls_frame.pack(fill=tk.X, pady=(12, 0))

        self.single_btn = ttk.Button(
            controls_frame, text="Single Measure (m)", command=lambda: self._send_command("m")
        )
        self.single_btn.grid(row=0, column=0, padx=4, pady=4)

        self.cont_on_btn = ttk.Button(
            controls_frame,
            text="Continuous ON (c on)",
            command=lambda: self._send_command("c on"),
        )
        self.cont_on_btn.grid(row=0, column=1, padx=4, pady=4)

        self.cont_off_btn = ttk.Button(
            controls_frame,
            text="Continuous OFF (c off)",
            command=lambda: self._send_command("c off"),
        )
        self.cont_off_btn.grid(row=0, column=2, padx=4, pady=4)

        for widget in (
            self.single_btn,
            self.cont_on_btn,
            self.cont_off_btn,
        ):
            widget.configure(state=tk.DISABLED)

        log_frame = ttk.LabelFrame(main, text="Device Log", padding=10)
        log_frame.pack(fill=tk.BOTH, expand=True, pady=(12, 0))

        self.log_text = tk.Text(log_frame, height=14, wrap=tk.WORD)
        self.log_text.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.log_text.configure(state=tk.DISABLED)

        scroll = ttk.Scrollbar(log_frame, command=self.log_text.yview)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.log_text.configure(yscrollcommand=scroll.set)

        status_bar = ttk.Label(main, textvariable=self.status_text, anchor="w")
        status_bar.pack(fill=tk.X, pady=(8, 0))

    def _refresh_ports(self):
        ports = [p.device for p in list_ports.comports()]
        self.port_combo["values"] = ports
        if ports and self.port_combo.get() not in ports:
            self.port_combo.set(ports[0])
        if not ports:
            self.port_combo.set("")

    def _connect(self):
        if self.serial_port and self.serial_port.is_open:
            return

        port = self.port_combo.get().strip()
        if not port:
            messagebox.showerror("No Port", "Select a COM port first.")
            return

        baud = 115200

        try:
            self.serial_port = serial.Serial(port=port, baudrate=baud, timeout=0.2)
            self.stop_event.clear()
            self.reader_thread = threading.Thread(target=self._reader_loop, daemon=True)
            self.reader_thread.start()

            self.connection_state.set(f"Connected: {port} @ {baud}")
            self.status_text.set("Connected")
            self._set_connected_controls(True)
            self._append_log(f"Connected to {port} at {baud}.")
        except Exception as exc:
            messagebox.showerror("Connection Error", str(exc))

    def _disconnect(self):
        self.stop_event.set()
        if self.serial_port:
            try:
                self.serial_port.close()
            except Exception:
                pass
        self.serial_port = None
        self.connection_state.set("Disconnected")
        self.status_text.set("Disconnected")
        self._set_connected_controls(False)
        self._append_log("Disconnected.")

    def _set_connected_controls(self, connected: bool):
        self.connect_button.configure(state=tk.DISABLED if connected else tk.NORMAL)
        self.disconnect_button.configure(state=tk.NORMAL if connected else tk.DISABLED)
        state = tk.NORMAL if connected else tk.DISABLED
        for widget in (
            self.single_btn,
            self.cont_on_btn,
            self.cont_off_btn,
        ):
            widget.configure(state=state)

    def _send_command(self, command: str):
        if not self.serial_port or not self.serial_port.is_open:
            self.status_text.set("Not connected")
            return

        try:
            self.serial_port.write((command + "\n").encode("utf-8"))
            self.status_text.set(f"Sent: {command}")
            self._append_log(f"> {command}")
        except Exception as exc:
            self.status_text.set("Write failed")
            self._append_log(f"Write error: {exc}")

    def _reader_loop(self):
        while not self.stop_event.is_set():
            if not self.serial_port or not self.serial_port.is_open:
                break
            try:
                raw = self.serial_port.readline()
                if not raw:
                    continue
                line = raw.decode("utf-8", errors="replace").strip()
                if line:
                    self.incoming.put(line)
            except Exception as exc:
                self.incoming.put(f"__ERROR__:{exc}")
                break

    def _poll_incoming(self):
        while True:
            try:
                line = self.incoming.get_nowait()
            except queue.Empty:
                break

            if line.startswith("__ERROR__:"):
                self._append_log(f"Serial error: {line[10:]}")
                self.status_text.set("Serial error")
                self._disconnect()
                break

            self._handle_line(line)

        self.root.after(80, self._poll_incoming)

    def _handle_line(self, line: str):
        self._append_log(line)
        try:
            payload = json.loads(line)
        except json.JSONDecodeError:
            return

        msg_type = payload.get("type")
        if msg_type == "hello":
            self.status_text.set("Device ready")
            return

        if msg_type == "ack":
            cmd = payload.get("cmd", "")
            state = payload.get("state")
            value = payload.get("value")
            if state is not None:
                self.status_text.set(f"ACK: {cmd} -> {state}")
            elif value is not None:
                self.status_text.set(f"ACK: {cmd} -> {value}")
            else:
                self.status_text.set(f"ACK: {cmd}")
            return

        if msg_type == "meas":
            ok = payload.get("ok", False)
            if ok:
                meters = payload.get("m")
                unit = payload.get("unit", "m")
                self.last_measurement.set(f"{meters:.1f} {unit}")
                self.last_measurement_timestamp = time.monotonic()
                self.measurement_age.set("Age: 0.0 s")
                self.status_text.set("Measurement updated")
            else:
                reason = payload.get("reason", "unknown")
                self.status_text.set(f"Measurement failed: {reason}")
            return

        if msg_type == "err":
            reason = payload.get("reason", "error")
            self.status_text.set(f"Device error: {reason}")

    def _append_log(self, text: str):
        self.log_text.configure(state=tk.NORMAL)
        self.log_text.insert(tk.END, text + "\n")
        self.log_text.see(tk.END)
        self.log_text.configure(state=tk.DISABLED)

    def _update_measurement_age(self):
        if self.last_measurement_timestamp is None:
            self.measurement_age.set("Age: --")
        else:
            age_seconds = max(0.0, time.monotonic() - self.last_measurement_timestamp)
            self.measurement_age.set(f"Age: {age_seconds:.1f} s")
        self.root.after(200, self._update_measurement_age)

    def _on_close(self):
        self._disconnect()
        self.root.destroy()


def main():
    root = tk.Tk()
    JC02InterfaceApp(root)
    root.mainloop()


if __name__ == "__main__":
    main()