# Triage labels

`/triage` speaks in five state roles and two category roles. On smply's tracker
([`issue-tracker.md`](issue-tracker.md)) each role is the GitHub label of the
same name. smply adds one label to each set. A triaged issue carries exactly
one category and one state.

| State label | Meaning |
| ----------- | ------- |
| `needs-triage` | The maintainer needs to evaluate it |
| `needs-info` | Waiting on the reporter for more information |
| `ready-for-agent` | Fully specified; an agent can take it without further questions |
| `ready-for-human` | Needs a person: the hardware bench, an account, or a judgement call |
| `wontfix` | Will not be done; the issue is closed as not planned |
| `deferred` (smply's own) | Triaged and accepted, but not worth doing until the **When** in its body arrives |

| Category label | Meaning |
| -------------- | ------- |
| `bug` | Something is broken |
| `enhancement` | A new feature or an improvement |
| `question` (smply's own) | A decision is needed before there is work to do |

`deferred` is a resting state, so "show me what needs attention" leaves it out.
An issue leaves it when its **When** arrives: move it to `needs-triage`, or
straight to a `ready-for-…` label if the body is already a full specification.

An issue `nightly-fuzz.yml` opens arrives with only `fuzz`. Treat it as
unlabelled: it still needs a category and a state.

## Rejected requests

Upstream keeps rejected requests in `.out-of-scope/`. smply has no such
directory. The closed `wontfix` issue is the record, so its last comment must
give the reasoning. To check for a prior rejection, list the closed issues
labelled `wontfix`, and read the resolved open questions in
[`roadmap.md`](../roadmap.md). A rejection that is a design decision is an ADR.
