-- Optional cloud backup for completed tests. Only the web server writes here.
create table if not exists public.agromind_tests (
  id uuid primary key,
  name text not null,
  saved_at timestamptz not null,
  result jsonb not null
);

alter table public.agromind_tests enable row level security;
revoke all on public.agromind_tests from public, anon, authenticated;
grant select, insert, update on public.agromind_tests to service_role;
