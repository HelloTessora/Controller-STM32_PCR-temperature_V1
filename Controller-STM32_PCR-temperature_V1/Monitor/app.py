
import os
import sys
import time
import csv
import re
import threading
import webbrowser

import serial
from serial.tools import list_ports

from datetime import datetime
from flask import Flask, jsonify, render_template, request

from openpyxl import Workbook, load_workbook
from openpyxl.styles import Font, PatternFill, Alignment


# ==========================================
# APPLICATION CONFIGURATION
# ==========================================

if getattr(sys, "frozen", False):
    BUNDLE_DIR = sys._MEIPASS
    BASE_DIR = os.path.dirname(sys.executable)
else:
    BUNDLE_DIR = os.path.dirname(os.path.abspath(__file__))
    BASE_DIR = BUNDLE_DIR


app = Flask(
    __name__,
    template_folder=os.path.join(BUNDLE_DIR, "templates"),
    static_folder=os.path.join(BUNDLE_DIR, "static")
)

print("BUNDLE_DIR:", BUNDLE_DIR)
print("TEMPLATE FILE:", os.path.join(BUNDLE_DIR, "templates", "index.html"))

# ==========================================
# SERIAL CONFIGURATION
# ==========================================

BAUDRATE = 115200

ser = None
serial_write_lock = threading.RLock()

serial_status = {
    "connected": False,
    "message": "Waiting for STM32",
    "port": None
}


# ==========================================
# DATA STORAGE
# ==========================================

DOCUMENTS_DIR = os.path.join(
    os.path.expanduser("~"),
    "Documents"
)

DATA_FOLDER = os.path.join(
    DOCUMENTS_DIR,
    "PCR-Temperature Monitor",
    "Data"
)

os.makedirs(DATA_FOLDER, exist_ok=True)


# ==========================================
# SENSOR DATA
# ==========================================

ntc_data = {
    f"T{i}": None for i in range(1, 10)
}

raw_ntc_data = {
    f"N{i}": [None] * 5 for i in range(1, 10)
}

cycle_id = 0
cycle_timestamp = None

data_lock = threading.Lock()

# ==========================================
# RECORDING SESSION
# ==========================================

session_lock = threading.Lock()
excel_lock = threading.Lock()

session = {
    "active": False,
    "mode": None,
    "duration": 0,
    "interval": 1,
    "start_time": None,
    "end_time": None,
    "remaining": 0,
    "rows": 0,
    "status": "Idle",
    "filename": None,

     "last_saved_cycle": 0
}


# ==========================================
# SERIAL PORT DISCOVERY
# ==========================================

def get_available_ports():

    ports = []

    for port in list_ports.comports():

        ports.append({
            "device": port.device,
            "description": port.description,
            "hwid": port.hwid
        })

    return ports


# ==========================================
# SERIAL READER
# ==========================================

def read_serial():

    global ser
    global cycle_id
    global cycle_timestamp

    while True:

        with serial_write_lock:
            connection = ser

        if connection is None:
            time.sleep(0.1)
            continue

        try:

            if not connection.is_open:
                raise serial.SerialException(
                    "Serial port is closed."
                )

            line = connection.readline().decode(
                "utf-8",
                errors="ignore"
            ).strip()

            if not line:
                continue

            # ==========================================
            # VALIDATE FRAME
            # ==========================================

            if not line.startswith("C:"):
                continue

            if not line.endswith("|END"):
                continue

            parts = line.split("|")

            if len(parts) != 11:
                continue

            try:
                incoming_cycle = int(parts[0].split(":")[1])
            except (ValueError, IndexError):
                continue

            # ==========================================
            # PARSE NTC DATA
            # ==========================================

            parsed_raw = {}
            parsed_average = {}

            valid_frame = True

            for i in range(1, 10):

                sensor_part = parts[i]

                if ":" not in sensor_part:
                    valid_frame = False
                    break

                sensor_label, values_text = sensor_part.split(
                    ":", 1
                )

                if sensor_label != f"N{i}":
                    valid_frame = False
                    break

                try:
                    values = [
                        float(value)
                        for value in values_text.split(",")
                    ]
                except ValueError:
                    valid_frame = False
                    break

                # Lima raw temperature + satu average
                if len(values) != 6:
                    valid_frame = False
                    break

                # Validasi angka hasil pembacaan
                if not all(
                    -100.0 <= value <= 200.0
                    for value in values
                ):
                    valid_frame = False
                    break

                parsed_raw[f"N{i}"] = values[:5]
                parsed_average[f"T{i}"] = values[5]

            if not valid_frame:
                continue

            # ==========================================
            # PUBLISH COMPLETE CYCLE
            # ==========================================

            timestamp = datetime.now().isoformat(
                timespec="milliseconds"
            )

            with data_lock:

                raw_ntc_data.update(parsed_raw)
                ntc_data.update(parsed_average)

                cycle_id = incoming_cycle
                cycle_timestamp = timestamp

        except (serial.SerialException, OSError) as error:

            print("Serial Error:", error)

            with serial_write_lock:

                if ser is connection:

                    ser = None

                    try:
                        connection.close()
                    except Exception:
                        pass

                    serial_status.update({
                        "connected": False,
                        "message": "STM32 disconnected",
                        "port": None
                    })

            stop_recording(
                "Error: STM32 disconnected"
            )

            time.sleep(0.2)

# ==========================================
# SEND COMMAND TO STM32
# ==========================================

def send_stm32_command(command):

    global ser

    try:

        with serial_write_lock:

            if ser is None or not ser.is_open:
                print("STM32 is not connected")
                return False

            ser.write(
                (command + "\r\n").encode("utf-8")
            )

            ser.flush()

        print("Command sent:", command)

        return True

    except (serial.SerialException, OSError) as error:

        print("Command error:", error)

        return False

# ==========================================
# WRITE ONE COMPLETE CYCLE TO EXCEL
# ==========================================

def save_cycle_to_excel(filename, snapshot):

    raw_row = [
        snapshot["timestamp"],
        snapshot["cycle_id"]
    ]

    # Lima raw temperature untuk setiap NTC
    for i in range(1, 10):

        raw_row.extend(
            snapshot["raw"][f"N{i}"]
        )

    # Average dari STM32
    average_row = [
        snapshot["cycle_id"],
        snapshot["timestamp"]
    ]

    average_row.extend(
        snapshot["temperature"][f"T{i}"]
        for i in range(1, 10)
    )

    workbook = load_workbook(filename)

    try:

        workbook["Raw Data"].append(raw_row)

        workbook["Average 5 Samples"].append(
            average_row
        )

        workbook.save(filename)

    finally:
        workbook.close()

# ==========================================
# RECORDING WORKER
# ==========================================

def recording_worker():

    current_filename = None
    last_save_time = None

    while True:

        # ==========================================
        # CHECK SESSION
        # ==========================================

        with session_lock:

            active = session["active"]

            if active:

                mode = session["mode"]
                interval = session["interval"]
                duration = session["duration"]
                start = session["start_time"]
                filename = session["filename"]

                elapsed = time.monotonic() - start

                session["remaining"] = max(
                    0,
                    duration - elapsed
                )

                should_stop = (
                    mode == "timed"
                    and session["remaining"] <= 0
                )

            else:
                should_stop = False

        if not active:

            current_filename = None
            last_save_time = None

            time.sleep(0.05)
            continue

        if should_stop:

            stop_recording("Completed")
            continue

        if not serial_status["connected"]:

            time.sleep(0.1)
            continue

        # ==========================================
        # INITIALIZE NEW SESSION
        # ==========================================

        if current_filename != filename:

            current_filename = filename
            last_save_time = None

        # ==========================================
        # GET SENSOR SNAPSHOT
        # ==========================================

        with data_lock:

            snapshot = {
                "raw": {
                    key: value.copy()
                    for key, value in raw_ntc_data.items()
                },

                "temperature": ntc_data.copy(),

                "cycle_id": cycle_id,
                "timestamp": cycle_timestamp
            }

        # ==========================================
        # VALIDATE SENSOR DATA
        # ==========================================

        if snapshot["timestamp"] is None:

            time.sleep(0.05)
            continue

        complete = all(

            snapshot["raw"].get(f"N{i}") is not None
            and len(snapshot["raw"].get(f"N{i}", [])) == 5
            and all(
                value is not None
                for value in snapshot["raw"][f"N{i}"]
            )
            and snapshot["temperature"].get(f"T{i}") is not None

            for i in range(1, 10)
        )

        if not complete:

            time.sleep(0.05)
            continue

        # ==========================================
        # CHECK NEW CYCLE
        # ==========================================

        with session_lock:

            last_saved_cycle = session["last_saved_cycle"]

        if snapshot["cycle_id"] <= last_saved_cycle:

            time.sleep(0.05)
            continue

        # ==========================================
        # CHECK INTERVAL
        # ==========================================

        now = time.monotonic()

        if (
            last_save_time is not None
            and now - last_save_time < interval
        ):

            time.sleep(0.05)
            continue

        # ==========================================
        # SAVE DATA
        # ==========================================

        try:

            with excel_lock:

                with session_lock:

                    if (
                        not session["active"]
                        or session["filename"] != filename
                        or snapshot["cycle_id"] <= session["last_saved_cycle"]
                    ):
                        continue

                save_cycle_to_excel(
                    filename,
                    snapshot
                )

                with session_lock:

                    if session["filename"] == filename:

                        session["last_saved_cycle"] = (
                            snapshot["cycle_id"]
                        )

                        session["rows"] += 1

            last_save_time = time.monotonic()

        except Exception as error:

            print("Excel Recording Error:", error)

            stop_recording(
                f"Error: {error}"
            )

            continue

        time.sleep(0.05)

# ==========================================
# STOP RECORDING
# ==========================================

def stop_recording(status="Manually Stopped"):

    with session_lock:

        if not session["active"]:
            return False

        filename = session["filename"]

        session["active"] = False

        session["end_time"] = datetime.now().isoformat(
            timespec="milliseconds"
        )

        session["remaining"] = 0
        session["status"] = status

    # Tunggu worker menyelesaikan penulisan yang sedang berjalan
    with excel_lock:

        with data_lock:

            snapshot = {
                "raw": {
                    key: value.copy()
                    for key, value in raw_ntc_data.items()
                },

                "temperature": ntc_data.copy(),

                "cycle_id": cycle_id,
                "timestamp": cycle_timestamp
            }

        with session_lock:

            last_saved_cycle = session["last_saved_cycle"]

        complete = (

            snapshot["timestamp"] is not None

            and all(

                snapshot["raw"].get(f"N{i}") is not None
                and len(snapshot["raw"].get(f"N{i}", [])) == 5
                and all(
                    value is not None
                    for value in snapshot["raw"][f"N{i}"]
                )
                and snapshot["temperature"].get(f"T{i}") is not None

                for i in range(1, 10)
            )
        )

        if (
            complete
            and snapshot["cycle_id"] > last_saved_cycle
        ):

            try:

                save_cycle_to_excel(
                    filename,
                    snapshot
                )

                with session_lock:

                    if session["filename"] == filename:

                        session["last_saved_cycle"] = (
                            snapshot["cycle_id"]
                        )

                        session["rows"] += 1

            except Exception as error:

                print("Final Excel Save Error:", error)

                with session_lock:
                    session["status"] = (
                        f"Error during final save: {error}"
                    )

    send_stm32_command("STOP")

    return True

# ==========================================
# DASHBOARD ROUTE
# ==========================================

@app.route("/")
def index():

    return render_template("index.html")


# ==========================================
# SERIAL PORT API
# ==========================================

@app.route("/api/ports", methods=["GET"])
def get_ports():

    return jsonify({
        "success": True,
        "ports": get_available_ports()
    })


# ==========================================
# CONNECT STM32 API
# ==========================================

@app.route("/api/connect", methods=["POST"])
def connect_stm32():

    global ser

    config = request.get_json(silent=True) or {}

    selected_port = config.get("port")

    if not selected_port:

        return jsonify({
            "success": False,
            "message": "Please select a serial port."
        }), 400

    available_ports = get_available_ports()

    valid_port = any(
        port["device"] == selected_port
        for port in available_ports
    )

    if not valid_port:

        return jsonify({
            "success": False,
            "message": "Selected serial port is not available."
        }), 404

    try:

        with serial_write_lock:

            if ser is not None and ser.is_open:

                return jsonify({
                    "success": False,
                    "message": "Another serial connection is already active."
                }), 409

            connection = serial.Serial(
                selected_port,
                BAUDRATE,
                timeout=1
            )

            connection.reset_input_buffer()

            ser = connection

            serial_status.update({
                "connected": True,
                "message": "STM32 Connected",
                "port": selected_port
            })

        print("STM32 Connected:", selected_port)

        return jsonify({
            "success": True,
            "message": f"STM32 successfully connected on {selected_port}.",
            "port": selected_port
        })

    except (serial.SerialException, OSError) as error:

        serial_status.update({
            "connected": False,
            "message": str(error),
            "port": None
        })

        return jsonify({
            "success": False,
            "message": str(error)
        }), 503


# ==========================================
# DISCONNECT STM32 API
# ==========================================

@app.route("/api/disconnect", methods=["POST"])
def disconnect_stm32():

    global ser

    with session_lock:

        if session["active"]:

            return jsonify({
                "success": False,
                "message": "Stop recording before disconnecting STM32."
            }), 409

    with serial_write_lock:

        if ser is None:

            return jsonify({
                "success": False,
                "message": "STM32 is already disconnected."
            }), 400

        try:
            ser.close()
        except Exception:
            pass

        ser = None

        serial_status.update({
            "connected": False,
            "message": "STM32 disconnected",
            "port": None
        })

    print("STM32 Disconnected")

    return jsonify({
        "success": True,
        "message": "STM32 successfully disconnected."
    })


# ==========================================
# SENSOR DATA API
# ==========================================

@app.route("/api/data")
def get_data():

    with data_lock:
        sensors = ntc_data.copy()

    return jsonify({
        "sensors": sensors,
        "serial": serial_status.copy()
    })


# ==========================================
# SESSION STATUS API
# ==========================================

@app.route("/api/session")
def get_session():

    with session_lock:

        result = session.copy()

    if result["active"] and result["mode"] == "timed":

        result["remaining"] = max(
            0,
            result["duration"] - (
                time.monotonic() - result["start_time"]
            )
        )

    result.pop("start_time", None)
    result.pop("filename", None)

    return jsonify(result)


# ==========================================
# DATA STORAGE API
# ==========================================

@app.route("/api/storage", methods=["GET"])
def get_storage_location():

    return jsonify({
        "success": True,
        "path": DATA_FOLDER
    })


# ==========================================
# OPEN DATA FOLDER API
# ==========================================

@app.route("/api/open-data-folder", methods=["POST"])
def open_data_folder():

    try:

        os.makedirs(DATA_FOLDER, exist_ok=True)

        os.startfile(
            os.path.normpath(DATA_FOLDER)
        )

        return jsonify({
            "success": True,
            "message": "Data folder opened successfully."
        })

    except Exception as error:

        return jsonify({
            "success": False,
            "message": str(error)
        }), 500


# ==========================================
# START RECORDING API
# ==========================================


@app.route("/api/start", methods=["POST"])
def start_recording():

    if not serial_status["connected"]:
        return jsonify({
            "success": False,
            "message": "STM32 is not connected."
        }), 400

    config = request.get_json(silent=True) or {}

    mode = config.get("mode")
    interval = config.get("interval")
    duration = config.get("duration", 0)

    if mode not in ("manual", "timed"):
        return jsonify({
            "success": False,
            "message": "Invalid recording mode."
        }), 400

    try:
        interval = float(interval)
        duration = int(duration)

    except (TypeError, ValueError):
        return jsonify({
            "success": False,
            "message": "Invalid interval or duration."
        }), 400

    if interval not in (0.5, 1.0, 2.0, 5.0, 10.0):
        return jsonify({
            "success": False,
            "message": "Invalid sampling interval."
        }), 400

    if mode == "timed" and not (1 <= duration <= 86400):
        return jsonify({
            "success": False,
            "message": "Duration must be between 1 and 86400 seconds."
        }), 400

    with session_lock:

        if session["active"]:
            return jsonify({
                "success": False,
                "message": "Recording is already running."
            }), 409

        now = datetime.now()

        filename = os.path.join(
            DATA_FOLDER,
            f"PCR-Temp_Test_{now.strftime('%Y%m%d_%H%M%S')}.xlsx"
        )

        try:
            workbook = Workbook()

            # ==========================================
            # SHEET 1: RAW DATA
            # ==========================================

            raw_sheet = workbook.active
            raw_sheet.title = "Raw Data"

            raw_sheet.append([
                "Timestamp",
                "Cycle",

                *[
                    f"N{i} Sample {j} (°C)"
                    for i in range(1, 10)
                    for j in range(1, 6)
                ]
            ])

            # ==========================================
            # SHEET 2: AVERAGE 5 SAMPLES
            # ==========================================

            avg_sheet = workbook.create_sheet("Average 5 Samples")

            avg_sheet.append([
                "Cycle",
                "Timestamp",

                *[
                    f"T{i} Average (°C)" if i != 9
                    else "T9 Ambient Average (°C)"
                    for i in range(1, 10)
                ]
            ])

            workbook.save(filename)
            workbook.close()

        except Exception as error:
            return jsonify({
                "success": False,
                "message": str(error)
            }), 500

        with data_lock:
            initial_cycle_id = cycle_id

        if not send_stm32_command("START"):
            return jsonify({
                "success": False,
                "message": "Failed to send START command to STM32."
            }), 503

        session.update({
            "active": True,
            "mode": mode,
            "duration": duration if mode == "timed" else 0,
            "interval": interval,
            "start_time": time.monotonic(),
            "end_time": None,
            "remaining": duration if mode == "timed" else 0,
            "rows": 0,
            "status": "Recording",
            "filename": filename,
            "last_saved_cycle": initial_cycle_id
        })

    return jsonify({
        "success": True,
        "message": "Recording started."
    })

# ==========================================
# STOP RECORDING API
# ==========================================

@app.route("/api/stop", methods=["POST"])
def stop_route():

    stopped = stop_recording("Manually Stopped")

    if not stopped:

        return jsonify({
            "success": False,
            "message": "No active recording session."
        }), 400

    return jsonify({
        "success": True,
        "message": "Recording stopped."
    })


# ==========================================
# APPLICATION STARTUP
# ==========================================

if __name__ == "__main__":

    threading.Thread(
        target=read_serial,
        daemon=True
    ).start()

    threading.Thread(
        target=recording_worker,
        daemon=True
    ).start()

    threading.Timer(
        1.5,
        lambda: webbrowser.open(
            "http://127.0.0.1:5000"
        )
    ).start()

    app.run(
        host="127.0.0.1",
        port=5000,
        debug=False,
        use_reloader=False
    )
