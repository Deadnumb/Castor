# Agent chat

The center-right Agent Chat pane lets users type prompts, stream replies smoothly at high frame rate, switch active models, and clear the conversation via `New Task`.

## Sub-features

- `chat-send-button` sends a prompt by filling `chat_input` and clicking `btn_chat_send`.
- `chat-send-enter` sends a prompt by pressing `Enter` inside `chat_input`.
- `chat-model-cycle` cycles the active model via `btn_model_selector` or `sidebar_model_status`.
- `chat-new-task` resets the message list via `btn_new_task`.

## How to get to it (user POV)

- Click the bottom composer input (`chat_input`), type a prompt, and press `Enter` or click the `>` send button (`btn_chat_send`).
- Click the model selector (`btn_model_selector`) in the composer footer or the bottom status row in the left sidebar (`sidebar_model_status`).
- Click `+ New Task` (`btn_new_task`) in the center workspace top bar.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `messageCount: 2`).

- **Send prompt and confirm streaming reply.**
  - `python tests\castor_ctl.py fill --run-id $RUN_ID chat_input "Verify streaming reply"`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_chat_send`
  - Sleep 0.8s, then run `python tests\castor_ctl.py doctor --run-id $RUN_ID`.
  - Observable result: `messageCount` increases from `2` to `4`, and `prop chat_input text` is `""`.
- **Cycle active model.**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_model_selector`
  - Observable result: model cycles (`Claude Sonnet` -> `Codex GPT-5` -> `Antigravity`).
- **Reset conversation via `New Task`.**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_new_task`
  - Run `python tests\castor_ctl.py doctor --run-id $RUN_ID`.
  - Observable result: `messageCount` becomes `0`.
- **Proof.** Capture screenshot before `New Task` reset:
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\$RUN_ID\chat-stream.png`

## Gotchas

- Sending a prompt while a previous stream is still running stops the previous stream and starts the new reply cleanly; wait ~0.8s before screenshotting so the streamed reply is fully rendered.
