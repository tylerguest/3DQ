#!/usr/bin/env python3
"""Local static gallery server with a workspace feedback submission endpoint."""

from datetime import datetime, timezone
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import tempfile
import threading
from urllib.parse import urlparse


ROOT = Path(__file__).resolve().parent.parent
SUBMISSIONS = ROOT / "research" / "feedback" / "submissions.json"
GENERATION_REQUESTS = ROOT / "research" / "feedback" / "generation_requests.json"
GENERATION_RESULTS = ROOT / "research" / "feedback" / "generation_results.json"
LOCK = threading.Lock()
MAX_BODY_BYTES = 1_000_000


class GalleryHandler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(ROOT), **kwargs)

    def do_POST(self):
        path = urlparse(self.path).path
        if path == "/api/queue-generation":
            self._queue_generation()
            return
        if path != "/api/submit-feedback":
            self.send_error(404, "Unknown endpoint")
            return

        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self.send_error(400, "Invalid content length")
            return
        if length <= 0 or length > MAX_BODY_BYTES:
            self.send_error(413, "Feedback payload is empty or too large")
            return

        try:
            payload = json.loads(self.rfile.read(length))
        except (json.JSONDecodeError, UnicodeDecodeError):
            self.send_error(400, "Feedback must be valid JSON")
            return
        feedback = payload.get("feedback") if isinstance(payload, dict) else None
        if not isinstance(feedback, list):
            self.send_error(400, "Feedback must include a list of concepts")
            return

        record = {
            "submittedAt": datetime.now(timezone.utc).isoformat(),
            "feedback": feedback,
        }
        with LOCK:
            SUBMISSIONS.parent.mkdir(parents=True, exist_ok=True)
            try:
                saved = json.loads(SUBMISSIONS.read_text()) if SUBMISSIONS.exists() else []
            except (json.JSONDecodeError, OSError):
                saved = []
            if not isinstance(saved, list):
                saved = []
            saved.append(record)
            with tempfile.NamedTemporaryFile(
                "w", encoding="utf-8", dir=SUBMISSIONS.parent, delete=False
            ) as temp:
                json.dump(saved, temp, ensure_ascii=False, indent=2)
                temp.write("\n")
                temp_path = Path(temp.name)
            os.replace(temp_path, SUBMISSIONS)

        response = json.dumps({"ok": True, "submission": len(saved)}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(response)))
        self.end_headers()
        self.wfile.write(response)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/api/generation-results":
            self._send_json(self._read_records(GENERATION_RESULTS))
            return
        super().do_GET()

    @staticmethod
    def _read_records(path):
        try:
            saved = json.loads(path.read_text(encoding="utf-8")) if path.exists() else []
        except (json.JSONDecodeError, OSError):
            saved = []
        return saved if isinstance(saved, list) else []

    def _send_json(self, payload, status=200):
        response = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(response)))
        self.end_headers()
        self.wfile.write(response)

    def _queue_generation(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self.send_error(400, "Invalid content length")
            return
        if length <= 0 or length > MAX_BODY_BYTES:
            self.send_error(413, "Generation request is empty or too large")
            return
        try:
            payload = json.loads(self.rfile.read(length))
        except (json.JSONDecodeError, UnicodeDecodeError):
            self.send_error(400, "Generation request must be valid JSON")
            return
        if not isinstance(payload, dict) or not isinstance(payload.get("category"), str):
            self.send_error(400, "Generation request must include a category")
            return
        request = {
            "requestId": datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ"),
            "createdAt": datetime.now(timezone.utc).isoformat(),
            "status": "pending",
            "request": payload,
        }
        with LOCK:
            saved = self._read_records(GENERATION_REQUESTS)
            saved.append(request)
            with tempfile.NamedTemporaryFile(
                "w", encoding="utf-8", dir=GENERATION_REQUESTS.parent, delete=False
            ) as temp:
                json.dump(saved, temp, ensure_ascii=False, indent=2)
                temp.write("\n")
                temp_path = Path(temp.name)
            os.replace(temp_path, GENERATION_REQUESTS)
        self._send_json({"ok": True, "request": request}, status=202)


if __name__ == "__main__":
    print(f"Gallery: http://127.0.0.1:8765/research/stereo-visualization-lab.html")
    print(f"Submissions: {SUBMISSIONS}")
    ThreadingHTTPServer(("127.0.0.1", 8765), GalleryHandler).serve_forever()
