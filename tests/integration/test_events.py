"""Kiểm thử nhiều kết nối TCP và dữ liệu sự kiện qua các lần chạy server."""
from pathlib import Path
import sys
import time
import unittest

from test_accounts import AN, PASSWORD, ServerCase


EMPTY = "200|OK|total=0|page=1|page_size=20|count=0"
DETAIL = "GET_EVENT_DETAIL|event_id=1"
UPDATE = "UPDATE_EVENT|event_id=1"
DELETE = "DELETE_EVENT|event_id=1"


class Events(ServerCase):
    server = Path(sys.argv.pop(1)).resolve() if __name__ == "__main__" else None

    def setUp(self):
        super().setUp()
        self.register()
        self.assertIn("user_id=1", self.an.request(AN))
        start = int(time.time()) + 3600
        self.create = (f"CREATE_EVENT|location=Hà Nội|start_time={start}|end_time={start+900}"
                       "|visibility=PUBLIC|title=Học TCP")
        self.assertTrue(self.an.request(self.create).startswith("201|CREATED|event_id=1|"))

    def login(self, name):
        client = self.connect()
        created = client.request(f"REGISTER|username={name}|password={PASSWORD}|full_name={name}")
        self.assertTrue(created.startswith("201|CREATED"), created)
        self.assertTrue(client.request(f"LOGIN|username={name}|password={PASSWORD}").startswith("200|OK"))
        return client

    def test_private_cleanup_and_notifications(self):
        member, owner_invite, other_invite, pending, rejected = [
            self.login(name) for name in ("Binh", "Chi", "Dat", "Hoa", "Lan")]
        # Dựng sẵn các trạng thái để kiểm tra riêng việc chuyển sang sự kiện riêng tư.
        self.db.executemany(
            "INSERT INTO event_participants(event_id,user_id,role,status,invited_by,created_at,updated_at)"
            " VALUES(1,?,'PARTICIPANT',?,?,1,1)",
            [(2, "ACCEPTED", None), (3, "INVITED", 1), (4, "INVITED", 2),
             (5, "REQUEST_PENDING", None), (6, "REJECTED", None)])
        self.assertEqual(member.request(DELETE), "403|NOT_EVENT_ORGANIZER")
        self.assertEqual(owner_invite.request(UPDATE + "|title=Test"), "403|NOT_EVENT_ORGANIZER")
        before = self.an.request(DETAIL)
        self.assertIn("invited_count=2|pending_request_count=1", before)
        self.assertEqual(self.an.request(UPDATE + "|title= Học TCP "), before)
        changed = self.an.request(UPDATE + "|visibility=PRIVATE|title=Học UDP")
        self.assertIn("invited_count=1|pending_request_count=0", changed)
        for client in (member, owner_invite):
            self.assertEqual(client.read(), "120|PUSH_EVENT_UPDATED|event_id=1|title=Học UDP"
                             "|changed_fields=title,visibility")
            self.assertIn("visibility=PRIVATE", client.request(DETAIL))
        self.assertEqual(other_invite.read(), "114|PUSH_INVITATION_REVOKED|event_id=1|title=Học UDP"
                         "|reason=EVENT_BECAME_PRIVATE")
        self.assertEqual(pending.read(), "112|PUSH_JOIN_DECIDED|event_id=1|title=Học UDP"
                         "|result=REJECTED|reason=EVENT_BECAME_PRIVATE")
        for client in (other_invite, pending, rejected):
            self.assertEqual(client.request("GET_EVENTS"), EMPTY)
            self.assertEqual(client.request(DETAIL), "404|EVENT_NOT_FOUND")
        self.assertEqual(self.an.request(DELETE), "200|OK")
        for client in (member, owner_invite):
            self.assertEqual(client.read(), "121|PUSH_EVENT_CANCELLED|event_id=1|title=Học UDP")
        for client in (member, owner_invite, other_invite, pending, rejected):
            self.assertEqual(client.request("PING"), "200|PONG")
        self.assertEqual(self.db.execute("SELECT count(*) FROM event_participants").fetchone(), (0,))

    def test_paging_pipeline_and_restart(self):
        self.an.send(self.create + " 2", "GET_EVENTS|page_size=1|page=2",
                     "GET_EVENT_MEMBERS|event_id=1", "PING")
        self.assertIn("event_id=2", self.an.read())
        self.assertEqual(self.an.read(), "200|OK|total=2|page=2|page_size=1|count=1")
        self.assertIn("ITEM|event_id=2|title=Học TCP 2", self.an.read())
        self.assertEqual(self.an.read(), "200|OK|total=1|page=1|page_size=20|count=1")
        self.assertIn("role=ORGANIZER|status=ACCEPTED", self.an.read())
        self.assertEqual(self.an.read(), "200|PONG")
        saved = self.an.request(UPDATE + r"|description=Phần 1\nA\|B")
        self.assertIn(r"description=Phần 1\nA\|B", saved)
        self.stop(self.process)
        self.start_server()
        client = self.connect()
        self.assertEqual(client.request(DETAIL), "401|AUTHENTICATION_REQUIRED")
        self.assertIn("user_id=1", client.request(AN))
        self.assertEqual(client.request(DETAIL), saved)
        self.assertEqual(client.request(DELETE), "200|OK")
        self.assertIn("event_id=2", client.request("GET_EVENT_DETAIL|event_id=2"))


if __name__ == "__main__":
    unittest.main()
